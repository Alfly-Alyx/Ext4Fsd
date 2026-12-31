#include <Ext2Srv.h>
#include <winioctl.h>

typedef unsigned char __u8;
#ifndef IRP_MJ_MAXIMUM_FUNCTION
#define IRP_MJ_MAXIMUM_FUNCTION 0x1b
#endif
#include "..\Ext4Fsd\include\common.h"

/*
 * Damaged volumes and logon
 *
 * When a damaged volume arrives, the shell shows its notification that the
 * drive has a problem and offers to repair it. If the volume was already
 * there when the user logs on, nothing arrives any more and Windows says
 * nothing. So the service asks the driver to announce the damaged volumes
 * again when the desktop is ready. The window and the repair are those of
 * Windows.
 */

/* the shell needs some time after its process was started */
#define EXT2_SHELL_NAME     L"explorer.exe"
#define EXT2_SHELL_POLL     2000
#define EXT2_SHELL_WAIT     180000
#define EXT2_SHELL_SETTLE   15000
/* it shows only one of two volumes that are announced at the same time */
#define EXT2_SHELL_NEXT     10000

static HANDLE   g_raStop = NULL;    /* the service is stopping */
static HANDLE   g_raLogon = NULL;   /* a user has logged on */
static HANDLE   g_raThread = NULL;

/* Does a user have a desktop ? */
static BOOL
Ext2IsShellRunning()
{
    PWTS_PROCESS_INFOW  info = NULL;
    DWORD               count = 0, i;
    BOOL                rc = FALSE;

    if (!WTSEnumerateProcessesW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &info, &count))
        return FALSE;

    for (i = 0; i < count && !rc; i++) {
        rc = info[i].SessionId != 0 && info[i].pProcessName &&
             _wcsicmp(info[i].pProcessName, EXT2_SHELL_NAME) == 0;
    }

    WTSFreeMemory(info);
    return rc;
}

/* Announce the volume again if it is one of ours and damaged */
static BOOL
Ext2AlertVolume(WCHAR Letter)
{
    WCHAR   root[] = L"A:\\", volume[] = L"\\\\.\\A:", fs[MAX_PATH] = {0};
    HANDLE  handle;
    DWORD   bytes = 0, state = 0;
    BOOL    rc = FALSE;

    root[0] = volume[4] = Letter;
    if (GetDriveTypeW(root) == DRIVE_REMOTE)
        return FALSE;
    if (!GetVolumeInformationW(root, NULL, 0, NULL, NULL, NULL, fs, MAX_PATH))
        return FALSE;
    if (_wcsicmp(fs, L"EXT2") && _wcsicmp(fs, L"EXT3") && _wcsicmp(fs, L"EXT4"))
        return FALSE;

    handle = CreateFileW(volume, GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL, OPEN_EXISTING, 0, NULL);
    if (handle == INVALID_HANDLE_VALUE)
        return FALSE;

    if (DeviceIoControl(handle, FSCTL_IS_VOLUME_DIRTY, NULL, 0,
                        &state, sizeof(state), &bytes, NULL) &&
        (state & VOLUME_IS_DIRTY)) {
        rc = DeviceIoControl(handle, FSCTL_EXT2_ALERT_DAMAGE, NULL, 0,
                             NULL, 0, &bytes, NULL);
    }

    CloseHandle(handle);
    return rc;
}

static unsigned __stdcall
Ext2RepairAlertEngine(VOID *arg)
{
    HANDLE  events[2] = {g_raStop, g_raLogon};
    DWORD   drives, waited;
    WCHAR   letter;

    /* no message box if a drive has no media */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    while (WaitForMultipleObjects(2, events, FALSE, INFINITE) ==
           WAIT_OBJECT_0 + 1) {

        for (waited = 0; !Ext2IsShellRunning() && waited < EXT2_SHELL_WAIT;
             waited += EXT2_SHELL_POLL) {
            if (WaitForSingleObject(g_raStop, EXT2_SHELL_POLL) != WAIT_TIMEOUT)
                return 0;
        }
        if (waited >= EXT2_SHELL_WAIT)
            continue;
        if (WaitForSingleObject(g_raStop, EXT2_SHELL_SETTLE) != WAIT_TIMEOUT)
            return 0;

        drives = GetLogicalDrives();
        for (letter = L'A'; letter <= L'Z'; letter++) {
            if ((drives & (1 << (letter - L'A'))) && Ext2AlertVolume(letter) &&
                WaitForSingleObject(g_raStop, EXT2_SHELL_NEXT) != WAIT_TIMEOUT)
                return 0;
        }
    }

    return 0;
}

/* A user has logged on, doesn't wait for the desktop */
VOID Ext2RequestRepairAlert()
{
    if (g_raLogon)
        SetEvent(g_raLogon);
}

BOOL Ext2StartRepairAlert()
{
    g_raStop = CreateEvent(NULL, TRUE, FALSE, NULL);
    g_raLogon = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (g_raStop && g_raLogon) {
        /* with an automatic logon the user can be faster than the service */
        if (Ext2IsShellRunning())
            SetEvent(g_raLogon);
        g_raThread = (HANDLE)_beginthreadex(NULL, 0, Ext2RepairAlertEngine,
                                            NULL, 0, NULL);
    }

    return g_raThread != NULL;
}

VOID Ext2StopRepairAlert()
{
    if (g_raThread) {
        SetEvent(g_raStop);
        WaitForSingleObject(g_raThread, 5000);
        CloseHandle(g_raThread);
        g_raThread = NULL;
    }
}
