#include <Ext2Srv.h>
#include <winioctl.h>

typedef unsigned char __u8;
#ifndef IRP_MJ_MAXIMUM_FUNCTION
#define IRP_MJ_MAXIMUM_FUNCTION 0x1b
#endif
#include "..\Ext4Fsd\include\common.h"
#include "..\Ext2Mgr\ResizeEngine.h"

/*
 * Extend and shrink a volume in Disk Management or with diskpart
 *
 * Windows changes the partition and asks the driver for the new size of the
 * filesystem. The driver can't start e2fsck and resize2fs, so it asks this
 * service, that waits for it. If it doesn't run, the driver refuses.
 */

#define EXT2_RESIZE_DEVICE  L"\\\\.\\Ext2Fsd"
#define EXT2_RESIZE_POLL    10000   /* the driver can be started later */

static HANDLE           g_rsStop = NULL;    /* the service is stopping */
static HANDLE           g_rsIdle = NULL;    /* no volume is being changed */
static HANDLE           g_rsThread = NULL;

typedef struct _EXT2_RESIZE_WORK {
    HANDLE              Device;
    EXT2_RESIZE_REQUEST Request;
} EXT2_RESIZE_WORK, *PEXT2_RESIZE_WORK;

static BOOL
Ext2ResizeControl(PEXT2_RESIZE_WORK Work, ULONG Command, ULONG Value)
{
    DWORD   bytes = 0;

    Work->Request.Magic = EXT2_APP_RESIZE_MAGIC;
    Work->Request.Command = Command;
    Work->Request.Value = Value;
    return DeviceIoControl(Work->Device, IOCTL_APP_RESIZE,
                           &Work->Request, sizeof(EXT2_RESIZE_REQUEST),
                           &Work->Request, sizeof(EXT2_RESIZE_REQUEST),
                           &bytes, NULL);
}

/* this process may lock the volume although Windows has it open */
static void
Ext2ResizeStarted(void *Context, DWORD Process)
{
    Ext2ResizeControl((PEXT2_RESIZE_WORK)Context, APP_CMD_RESIZE_TOOL, Process);
}

/* e2fsck and resize2fs want a letter. A volume without one gets it meanwhile */
static CHAR
Ext2ResizeLetter(const WCHAR *Name, BOOL *Added)
{
    WCHAR   drive[] = L"A:", target[MAX_PATH];
    DWORD   drives = GetLogicalDrives();
    WCHAR   letter;

    *Added = FALSE;
    for (letter = L'A'; letter <= L'Z'; letter++) {
        drive[0] = letter;
        if (QueryDosDeviceW(drive, target, MAX_PATH) &&
            _wcsicmp(target, Name) == 0)
            return (CHAR)letter;
    }
    for (letter = L'Z'; letter >= L'D'; letter--) {
        drive[0] = letter;
        if ((drives & (1 << (letter - L'A'))) ||
            QueryDosDeviceW(drive, target, MAX_PATH))
            continue;
        if (DefineDosDeviceW(DDD_RAW_TARGET_PATH | DDD_NO_BROADCAST_SYSTEM,
                             drive, Name)) {
            *Added = TRUE;
            return (CHAR)letter;
        }
    }
    return 0;
}

/* Windows only shows its own message, the reason is in the event log */
static void
Ext2ResizeReport(PEXT2_RESIZE Resize, ULONGLONG Size, BOOL Success)
{
    static CHAR text[RESIZE_TEXT + 100];
    LPCSTR      strings[1] = {text};
    HANDLE      log = RegisterEventSourceA(NULL, "Ext2Srv");

    if (!log)
        return;
    if (Success)
        _snprintf(text, sizeof(text) - 1, "The size of the filesystem of "
                  "drive %c: was changed for Windows.", Resize->Letter);
    else
        _snprintf(text, sizeof(text) - 1, "The size of the filesystem of "
                  "drive %c: was not changed to %I64u KB (0: the size of the "
                  "volume). %s", Resize->Letter ? Resize->Letter : '?',
                  Size / 1024, Resize->Message);
    text[sizeof(text) - 1] = 0;
    ReportEventA(log, (WORD)(Success ? EVENTLOG_INFORMATION_TYPE :
                             EVENTLOG_ERROR_TYPE), 0, 1, NULL, 1, 0, strings,
                 NULL);
    DeregisterEventSource(log);
}

static BOOL
Ext2ResizeWork(PEXT2_RESIZE_WORK Work)
{
    static EXT2_RESIZE  resize;
    WCHAR               drive[] = L"A:";
    BOOL                added = FALSE, rc = FALSE;

    memset(&resize, 0, sizeof(resize));
    resize.Context = Work;
    resize.Started = Ext2ResizeStarted;
    if (Work->Request.Name[0])
        resize.Letter = Ext2ResizeLetter((WCHAR *)Work->Request.Name, &added);

    if (resize.Letter)
        rc = Ext2ResizeOnlyFilesystem(&resize, Work->Request.Size);
    Ext2ResizeReport(&resize, Work->Request.Size, rc);

    if (added) {
        drive[0] = resize.Letter;
        DefineDosDeviceW(DDD_RAW_TARGET_PATH | DDD_REMOVE_DEFINITION |
                         DDD_EXACT_MATCH_ON_REMOVE | DDD_NO_BROADCAST_SYSTEM,
                         drive, (WCHAR *)Work->Request.Name);
    }
    return rc;
}

static unsigned __stdcall
Ext2ResizeEngine(VOID *arg)
{
    EXT2_RESIZE_WORK    work;
    BOOL                rc;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    do {
        work.Device = CreateFileW(EXT2_RESIZE_DEVICE,
                                  GENERIC_READ | GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  NULL, OPEN_EXISTING, 0, NULL);
        if (work.Device == INVALID_HANDLE_VALUE)
            continue;

        memset(&work.Request, 0, sizeof(work.Request));
        while (Ext2ResizeControl(&work, APP_CMD_RESIZE_WAIT, 0)) {
            ResetEvent(g_rsIdle);
            rc = WaitForSingleObject(g_rsStop, 0) == WAIT_TIMEOUT &&
                 Ext2ResizeWork(&work);
            Ext2ResizeControl(&work, APP_CMD_RESIZE_DONE, rc ? 0 : 1);
            SetEvent(g_rsIdle);
        }
        CloseHandle(work.Device);
    } while (WaitForSingleObject(g_rsStop, EXT2_RESIZE_POLL) == WAIT_TIMEOUT);

    return 0;
}

BOOL Ext2StartResize()
{
    g_rsStop = CreateEvent(NULL, TRUE, FALSE, NULL);
    g_rsIdle = CreateEvent(NULL, TRUE, TRUE, NULL);
    if (g_rsStop && g_rsIdle)
        g_rsThread = (HANDLE)_beginthreadex(NULL, 0, Ext2ResizeEngine, NULL,
                                            0, NULL);

    return g_rsThread != NULL;
}

/* FALSE: a volume is still being changed */
BOOL Ext2StopResize(DWORD Timeout)
{
    typedef BOOL (WINAPI *CANCEL_IO)(HANDLE);
    CANCEL_IO   cancel;
    int         i;

    if (!g_rsThread)
        return TRUE;

    SetEvent(g_rsStop);
    if (WaitForSingleObject(g_rsIdle, Timeout) != WAIT_OBJECT_0)
        return FALSE;

    /*
     * The handle has to be closed before the service is reported as stopped.
     * As long as it is open Windows believes that it can change the size, and
     * the partition gets its new size before the filesystem.
     */
    cancel = (CANCEL_IO)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                       "CancelSynchronousIo");
    for (i = 0; i < 50; i++) {
        if (cancel)
            cancel(g_rsThread);
        if (WaitForSingleObject(g_rsThread, 100) == WAIT_OBJECT_0)
            break;
    }
    return TRUE;
}
