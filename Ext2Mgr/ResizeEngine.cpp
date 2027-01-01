/*
 * ResizeEngine.cpp: makes an ext2, ext3 or ext4 volume and its partition
 * bigger or smaller.
 *
 * The partition is changed with the same request to the disk that Disk
 * Management uses, and the filesystem by resize2fs.exe. Ext2Srv uses the second
 * part, for Disk Management and diskpart.
 */

#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ResizeEngine.h"
#include "..\Ext2Fmt\extcheck.h"

#define LOCK_RETRIES        25
#define PASSES              3

#define FEATURE_INCOMPAT_64BIT      0x0080

static BOOL Fail(PEXT2_RESIZE Resize, const char *Text)
{
    lstrcpynA(Resize->Message, Text, RESIZE_TEXT);
    return FALSE;
}

static BOOL FailError(PEXT2_RESIZE Resize, const char *Text, DWORD Error)
{
    _snprintf(Resize->Message, RESIZE_TEXT - 1, "%s (error %lu).", Text, Error);
    Resize->Message[RESIZE_TEXT - 1] = 0;
    return FALSE;
}

static void Step(PEXT2_RESIZE Resize, const char *Text)
{
    if (Resize->Step) {
        Resize->Step(Resize->Context, Text);
    }
}

static BOOL Control(HANDLE Handle, DWORD Code, void *In, DWORD InSize,
                    void *Out, DWORD OutSize)
{
    DWORD Bytes;

    return DeviceIoControl(Handle, Code, In, InSize, Out, OutSize, &Bytes,
                           NULL);
}

static HANDLE OpenVolume(PEXT2_RESIZE Resize, BOOL Write)
{
    CHAR Path[16];

    _snprintf(Path, sizeof(Path), "\\\\.\\%c:", Resize->Letter);
    return CreateFileA(Path, GENERIC_READ | (Write ? GENERIC_WRITE : 0),
                       FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, 0, NULL);
}

/*
 * The filesystem
 */

static BOOL ReadSuperblock(PEXT2_RESIZE Resize, HANDLE Handle)
{
    LARGE_INTEGER   Zero;
    PUCHAR          Buffer, Sb;
    ULONGLONG       Blocks;
    ULONG           Shift;
    DWORD           Bytes = 0;
    BOOL            rc = FALSE;

    Resize->FsSize = 0;
    Zero.QuadPart = 0;
    Buffer = (PUCHAR)VirtualAlloc(NULL, 4096, MEM_COMMIT, PAGE_READWRITE);
    if (!Buffer) {
        return Fail(Resize, "There is not enough memory.");
    }
    if (!SetFilePointerEx(Handle, Zero, NULL, FILE_BEGIN) ||
        !ReadFile(Handle, Buffer, 4096, &Bytes, NULL) || Bytes != 4096) {
        FailError(Resize, "The volume can't be read", GetLastError());
        goto out;
    }
    Sb = Buffer + 1024;
    Shift = *(PULONG)(Sb + 0x18);
    if (*(PUSHORT)(Sb + 0x38) != 0xEF53 || Shift > 6) {
        Fail(Resize, "No ext2, ext3 or ext4 filesystem was found.");
        goto out;
    }
    Blocks = *(PULONG)(Sb + 0x04);
    if (*(PULONG)(Sb + 0x60) & FEATURE_INCOMPAT_64BIT) {
        Blocks |= (ULONGLONG)*(PULONG)(Sb + 0x150) << 32;
    }
    Resize->BlockSize = 1024 << Shift;
    Resize->FsSize = Blocks * Resize->BlockSize;
    rc = TRUE;

out:
    VirtualFree(Buffer, 0, MEM_RELEASE);
    return rc;
}

/*
 * Runs one of the programs of e2fsprogs. Output gets the end of what it wrote.
 * Returns its exit code, or -1 if it can't be started.
 */
static int RunTool(PEXT2_RESIZE Resize, const char *Name,
                   const char *Arguments, CHAR *Output, DWORD Size)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    STARTUPINFOA        Startup;
    PROCESS_INFORMATION Process;
    CHAR                System[MAX_PATH], Command[2 * MAX_PATH], Buffer[512];
    HANDLE              Read = NULL, Write = NULL, Null;
    DWORD               Bytes, Length = 0, Drop, i, Code = (DWORD)-1;
    BOOL                Started;

    Output[0] = 0;
    if (!GetSystemDirectoryA(System, MAX_PATH) ||
        !CreatePipe(&Read, &Write, &Sa, 0)) {
        return -1;
    }
    SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);
    Null = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       &Sa, OPEN_EXISTING, 0, NULL);

    memset(&Startup, 0, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = Null;
    Startup.hStdOutput = Write;
    Startup.hStdError = Write;
    _snprintf(Command, sizeof(Command) - 1, "\"%s\\%s\" %s", System, Name,
              Arguments);
    Command[sizeof(Command) - 1] = 0;
    /* not a part of the group of a console: Ctrl-C must not stop it */
    Started = CreateProcessA(NULL, Command, NULL, NULL, TRUE,
                             CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP |
                             CREATE_SUSPENDED,
                             NULL, NULL, &Startup, &Process);
    CloseHandle(Write);
    CloseHandle(Null);
    if (!Started) {
        CloseHandle(Read);
        _snprintf(Output, Size - 1, "%s\\%s can't be started.", System, Name);
        Output[Size - 1] = 0;
        return -1;
    }

    if (Resize->Started) {
        Resize->Started(Resize->Context, Process.dwProcessId);
    }
    ResumeThread(Process.hThread);

    while (ReadFile(Read, Buffer, sizeof(Buffer), &Bytes, NULL) && Bytes) {
        for (i = 0; i < Bytes; i++) {
            if (Buffer[i] == '\r' || Buffer[i] == 0) {
                continue;
            }
            if (Length + 1 >= Size) {
                Drop = Size / 2;
                memmove(Output, Output + Drop, Length - Drop);
                Length -= Drop;
            }
            Output[Length++] = Buffer[i];
        }
    }
    Output[Length] = 0;
    CloseHandle(Read);
    WaitForSingleObject(Process.hProcess, INFINITE);
    GetExitCodeProcess(Process.hProcess, &Code);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);

    return (int)Code;
}

static BOOL FailTool(PEXT2_RESIZE Resize, const char *Text, const char *Output)
{
    _snprintf(Resize->Message, RESIZE_TEXT - 1, "%s\n\n%s", Text, Output);
    Resize->Message[RESIZE_TEXT - 1] = 0;
    return FALSE;
}

/* only repairs what is safe to repair without asking */
static BOOL CheckFilesystem(PEXT2_RESIZE Resize)
{
    CHAR    Arguments[32], Output[RESIZE_TEXT / 2];
    int     rc;

    Step(Resize, "Checking the filesystem...");
    _snprintf(Arguments, sizeof(Arguments), "-f -p %c:", Resize->Letter);
    rc = RunTool(Resize, "e2fsck.exe", Arguments, Output, sizeof(Output));
    if (rc == 0 || rc == 1) {
        return TRUE;
    }
    return FailTool(Resize, rc == 4 ?
                    "The filesystem has errors, its size was not changed. "
                    "Use \"Check and repair\" first." :
                    "The filesystem could not be checked, its size was not "
                    "changed. Close all files and windows of this drive and "
                    "try again.", Output);
}

/* Size is a multiple of 1024, 0 is the size of the volume */
static BOOL ResizeFilesystem(PEXT2_RESIZE Resize, ULONGLONG Size)
{
    CHAR    Arguments[64], Output[RESIZE_TEXT / 2], Repair[RESIZE_TEXT / 2];
    int     i, rc;

    if (Size) {
        _snprintf(Arguments, sizeof(Arguments), "%c: %I64uK", Resize->Letter,
                  Size / 1024);
    } else {
        _snprintf(Arguments, sizeof(Arguments), "%c:", Resize->Letter);
    }

    /*
     * resize2fs wants a filesystem that was not used after the last check. But
     * Windows can mount the volume between the two programs.
     */
    for (i = 0; i < PASSES; i++) {
        if (!CheckFilesystem(Resize)) {
            return FALSE;
        }
        Step(Resize, "Changing the size of the filesystem. "
                     "Don't switch off the computer...");
        rc = RunTool(Resize, "resize2fs.exe", Arguments, Output, sizeof(Output));
        if (rc == 0) {
            return TRUE;
        }
        if (strstr(Output, "Please run 'e2fsck -f ") == NULL) {
            break;
        }
    }
    /*
     * It stopped in the middle, for example since there was not enough space
     * for what it wanted to move. All files still have their blocks, but the
     * list of the free blocks is wrong until e2fsck has been run with -y.
     */
    if (strstr(Output, "aborted resize operation")) {
        Step(Resize, "Checking the filesystem...");
        _snprintf(Arguments, sizeof(Arguments), "-f -y %c:", Resize->Letter);
        rc = RunTool(Resize, "e2fsck.exe", Arguments, Repair, sizeof(Repair));
        if (rc != 0 && rc != 1) {
            return FailTool(Resize, "The size of the filesystem was not "
                            "changed, and it has errors now. Use \"Check and "
                            "repair\".", Repair);
        }
        if (strstr(Output, "No space left on device")) {
            return Fail(Resize, "The size of the filesystem was not changed, "
                        "there is not enough free space for it. Choose a "
                        "bigger size.");
        }
    }
    return FailTool(Resize, "The size of the filesystem was not changed.",
                    Output);
}

/* resize2fs refuses to say it if the filesystem is not clean */
static void QueryMinimum(PEXT2_RESIZE Resize)
{
    CHAR        Arguments[32], Output[RESIZE_TEXT / 2], *p;

    Resize->FsMinimum = 0;
    _snprintf(Arguments, sizeof(Arguments), "-P %c:", Resize->Letter);
    if (RunTool(Resize, "resize2fs.exe", Arguments, Output, sizeof(Output)) == 0) {
        p = strstr(Output, "minimum size of the filesystem: ");
        if (p) {
            Resize->FsMinimum = _strtoui64(strchr(p, ':') + 1, NULL, 10) *
                                Resize->BlockSize;
        }
    }
}

/*
 * The partition
 */

static BOOL IsExtended(PPARTITION_INFORMATION_EX Entry)
{
    return Entry->Mbr.PartitionType == 0x05 ||
           Entry->Mbr.PartitionType == 0x0F ||
           Entry->Mbr.PartitionType == 0x85;
}

/* finds out how far the partition can go */
static BOOL FindMaximum(PEXT2_RESIZE Resize, ULONGLONG Length)
{
    PDRIVE_LAYOUT_INFORMATION_EX    Layout = NULL;
    PPARTITION_INFORMATION_EX       Entry;
    GET_LENGTH_INFORMATION          DiskLength;
    DISK_GEOMETRY                   Geometry;
    ULONGLONG                       End, Limit, Start, Stop;
    CHAR                            Path[40];
    HANDLE                          Disk;
    DWORD                           Size = 256 * 1024, i;
    BOOL                            rc = FALSE;

    Resize->Maximum = Length;
    _snprintf(Path, sizeof(Path), "\\\\.\\PhysicalDrive%lu", Resize->Disk);
    Disk = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
    if (Disk == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    Layout = (PDRIVE_LAYOUT_INFORMATION_EX)malloc(Size);
    if (!Layout ||
        !Control(Disk, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Layout, Size) ||
        !Control(Disk, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &DiskLength,
                 sizeof(DiskLength)) ||
        !Control(Disk, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &Geometry,
                 sizeof(Geometry))) {
        goto out;
    }

    End = Resize->Start + Length;
    Limit = (ULONGLONG)DiskLength.Length.QuadPart;
    if (Layout->PartitionStyle == PARTITION_STYLE_GPT) {
        Stop = (ULONGLONG)(Layout->Gpt.StartingUsableOffset.QuadPart +
                           Layout->Gpt.UsableLength.QuadPart);
        Limit = min(Limit, Stop);
    } else if (Layout->PartitionStyle == PARTITION_STYLE_MBR) {
        /* first sector and number of sectors have 32 bits */
        Stop = 0xFFFFFFFFULL * Geometry.BytesPerSector;
        Limit = min(Limit, Stop);
    } else {
        goto out;
    }

    for (i = 0; i < Layout->PartitionCount; i++) {
        Entry = &Layout->PartitionEntry[i];
        if (Entry->PartitionLength.QuadPart == 0) {
            continue;
        }
        Start = (ULONGLONG)Entry->StartingOffset.QuadPart;
        Stop = Start + (ULONGLONG)Entry->PartitionLength.QuadPart;
        if (Start > Resize->Start) {
            /* also the tables of the logical partitions are entries */
            Limit = min(Limit, Start);
        } else if (Layout->PartitionStyle == PARTITION_STYLE_MBR &&
                   IsExtended(Entry) && Stop > Resize->Start) {
            Limit = min(Limit, Stop);
        }
    }

    /*
     * The table of a logical partition is in front of it, and is not always
     * in the list. It is in the free space before an aligned partition.
     */
    Limit -= Limit % RESIZE_ALIGN;
    for (i = 0; i < Layout->PartitionCount; i++) {
        Entry = &Layout->PartitionEntry[i];
        Start = (ULONGLONG)Entry->StartingOffset.QuadPart;
        if (Layout->PartitionStyle == PARTITION_STYLE_MBR &&
            IsExtended(Entry) && Start <= Resize->Start &&
            Start + (ULONGLONG)Entry->PartitionLength.QuadPart >
            Resize->Start && Limit > End + RESIZE_ALIGN) {
            Limit -= RESIZE_ALIGN;
            break;
        }
    }
    if (Limit > End) {
        Resize->Maximum = Limit - Resize->Start;
    }
    rc = TRUE;

out:
    free(Layout);
    CloseHandle(Disk);
    return rc;
}

/*
 * BitLocker keeps three copies of its keys at fixed places in the partition.
 * The filesystem has these blocks marked as bad, but resize2fs forgets that
 * when it moves blocks, and a smaller partition would cut a copy off. The
 * volume itself is decrypted, so this can only be seen on the disk. Also TRUE
 * if it can't be found out.
 */
static BOOL IsBitLocker(HANDLE Volume)
{
    static const UCHAR ToGo[2][16] = {
        { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A,
          0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 },
        { 0x3B, 0x4D, 0xA8, 0x92, 0x80, 0xDD, 0x0E, 0x4D,
          0x9E, 0x4E, 0xB1, 0xE3, 0x28, 0x4E, 0xAE, 0xD8 }
    };
    VOLUME_DISK_EXTENTS Extents;
    CHAR                Path[40];
    PUCHAR              Buffer;
    HANDLE              Disk;
    DWORD               Bytes;
    BOOL                Found = TRUE;
    int                 i;

    if (!Control(Volume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0,
                 &Extents, sizeof(Extents))) {
        /* not for a volume of another program, or one with several parts */
        Bytes = GetLastError();
        return Bytes != ERROR_MORE_DATA && Bytes != ERROR_INVALID_FUNCTION &&
               Bytes != ERROR_NOT_SUPPORTED &&
               Bytes != ERROR_INVALID_PARAMETER;
    }
    if (Extents.NumberOfDiskExtents != 1) {
        return FALSE;
    }
    _snprintf(Path, sizeof(Path), "\\\\.\\PhysicalDrive%lu",
              Extents.Extents[0].DiskNumber);
    Disk = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
    if (Disk == INVALID_HANDLE_VALUE) {
        return TRUE;
    }
    Buffer = (PUCHAR)VirtualAlloc(NULL, 4096, MEM_COMMIT, PAGE_READWRITE);
    if (Buffer &&
        SetFilePointerEx(Disk, Extents.Extents[0].StartingOffset, NULL,
                         FILE_BEGIN) &&
        ReadFile(Disk, Buffer, 4096, &Bytes, NULL) && Bytes == 4096) {
        Found = memcmp(Buffer + 3, "-FVE-FS-", 8) == 0;
        for (i = 0; i < 2; i++) {
            if (memcmp(Buffer + 160, ToGo[i], 16) == 0 ||
                memcmp(Buffer + 424, ToGo[i], 16) == 0) {
                Found = TRUE;
            }
        }
    }
    if (Buffer) {
        VirtualFree(Buffer, 0, MEM_RELEASE);
    }
    CloseHandle(Disk);
    return Found;
}

BOOL Ext2ResizeQuerySizes(PEXT2_RESIZE Resize)
{
    PARTITION_INFORMATION_EX    Partition;
    VOLUME_DISK_EXTENTS         Extents;
    GET_LENGTH_INFORMATION      Length;
    HANDLE                      Handle;
    BOOL                        rc = FALSE;

    Resize->Message[0] = 0;
    Resize->HasPartition = FALSE;
    Resize->FsMinimum = 0;

    Handle = OpenVolume(Resize, FALSE);
    if (Handle == INVALID_HANDLE_VALUE) {
        return FailError(Resize, "The drive can't be opened", GetLastError());
    }
    if (!ReadSuperblock(Resize, Handle)) {
        goto out;
    }
    if (IsBitLocker(Handle)) {
        Fail(Resize, "This drive uses BitLocker. The size of an ext2, ext3 or "
             "ext4 volume in BitLocker can't be changed.");
        goto out;
    }
    if (!Control(Handle, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length,
                 sizeof(Length))) {
        FailError(Resize, "The size of the drive is not known",
                  GetLastError());
        goto out;
    }
    Resize->VolumeSize = (ULONGLONG)Length.Length.QuadPart;
    Resize->Maximum = Resize->VolumeSize;

    /*
     * Only a volume that is exactly one partition. It isn't on a dynamic disk,
     * and an unlocked volume is smaller than the partition it is in.
     */
    if (Control(Handle, IOCTL_DISK_GET_PARTITION_INFO_EX, NULL, 0, &Partition,
                sizeof(Partition)) &&
        Control(Handle, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0,
                &Extents, sizeof(Extents)) &&
        Extents.NumberOfDiskExtents == 1 && Partition.PartitionNumber != 0 &&
        Extents.Extents[0].StartingOffset.QuadPart ==
        Partition.StartingOffset.QuadPart &&
        Partition.PartitionLength.QuadPart == Length.Length.QuadPart) {
        Resize->Disk = Extents.Extents[0].DiskNumber;
        Resize->Number = Partition.PartitionNumber;
        Resize->Start = (ULONGLONG)Partition.StartingOffset.QuadPart;
        Resize->HasPartition = FindMaximum(Resize, Resize->VolumeSize);
    }
    rc = TRUE;

out:
    CloseHandle(Handle);
    return rc;
}

BOOL Ext2ResizeQuery(PEXT2_RESIZE Resize)
{
    if (!Ext2ResizeQuerySizes(Resize)) {
        return FALSE;
    }
    if (Resize->FsSize <= Resize->VolumeSize) {
        QueryMinimum(Resize);
    }
    return TRUE;
}

/*
 * The lock tells that no file is open. The volume is mounted again afterwards,
 * so that the driver sees the new size.
 */
static BOOL ChangePartition(PEXT2_RESIZE Resize, LONGLONG Difference)
{
    DISK_GROW_PARTITION Grow;
    ULONGLONG           Wanted = Resize->VolumeSize + Difference;
    HANDLE              Handle;
    DWORD               Error = ERROR_SUCCESS;
    int                 i;

    Step(Resize, "Changing the size of the partition...");
    Handle = OpenVolume(Resize, TRUE);
    if (Handle == INVALID_HANDLE_VALUE) {
        return FailError(Resize, "The drive can't be opened", GetLastError());
    }
    for (i = 0; !Control(Handle, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0); i++) {
        if (i == LOCK_RETRIES) {
            Error = GetLastError();
            CloseHandle(Handle);
            return FailError(Resize, "The drive is in use, the size of the "
                             "partition was not changed. Close all files and "
                             "windows of this drive and try again", Error);
        }
        Sleep(200);
    }

    memset(&Grow, 0, sizeof(Grow));
    Grow.PartitionNumber = Resize->Number;
    Grow.BytesToGrow.QuadPart = Difference;
    if (!Control(Handle, IOCTL_DISK_GROW_PARTITION, &Grow, sizeof(Grow), NULL,
                 0)) {
        Error = GetLastError();
    }
    Control(Handle, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0);
    Control(Handle, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0);
    CloseHandle(Handle);
    if (Error) {
        return FailError(Resize, "Windows refused to change the size of the "
                         "partition", Error);
    }

    if (!Ext2ResizeQuerySizes(Resize)) {
        return FALSE;
    }
    if (Resize->VolumeSize != Wanted) {
        return Fail(Resize, "The partition doesn't have the expected size. "
                    "Restart Windows before you try again.");
    }
    return TRUE;
}

static BOOL RunSteps(PEXT2_RESIZE Resize, ULONGLONG Size)
{
    ULONGLONG   End, Old = Resize->VolumeSize;

    /* the end of the partition is aligned, like Windows does it */
    if (Size == 0 || Size > Resize->Maximum) {
        if (Size > Resize->Maximum) {
            return Fail(Resize, "There is not enough free space after the "
                        "partition for this size.");
        }
        Size = Resize->Maximum;
    } else if (Resize->HasPartition && Size != Old) {
        End = Resize->Start + Size + RESIZE_ALIGN - 1;
        End -= End % RESIZE_ALIGN;
        Size = min(End - Resize->Start, Resize->Maximum);
    }
    Size -= Size % 4096;

    if (Resize->FsSize > Old) {
        /*
         * The partition is too small for its filesystem. e2fsck refuses it,
         * but nothing is lost if the partition gets its old size again.
         */
        if (!Resize->HasPartition || Size < Resize->FsSize) {
            return Fail(Resize, "The partition is smaller than its "
                        "filesystem. It can only be made bigger, to at least "
                        "the size of the filesystem.");
        }
    } else if (!CheckFilesystem(Resize)) {
        return FALSE;
    }

    if (Size > Old) {
        return ChangePartition(Resize, (LONGLONG)(Size - Old)) &&
               ResizeFilesystem(Resize, 0);
    }
    if (Size == Old || !Resize->HasPartition) {
        return ResizeFilesystem(Resize, Size == Old ? 0 : Size);
    }

    /* the partition is only cut when the new end of the filesystem is known */
    if (!ResizeFilesystem(Resize, Size) || !Ext2ResizeQuerySizes(Resize)) {
        return FALSE;
    }
    if (Resize->VolumeSize != Old || !Resize->HasPartition ||
        Resize->FsSize > Size) {
        return Fail(Resize, "The filesystem doesn't have the expected size, "
                    "the partition was not changed.");
    }
    return ChangePartition(Resize, -(LONGLONG)(Old - Size));
}

BOOL Ext2ResizeRun(PEXT2_RESIZE Resize, ULONGLONG Size)
{
    HANDLE      Handle;
    const char  *Problem;
    BOOL        rc;

    Resize->Message[0] = 0;
    Handle = OpenVolume(Resize, FALSE);
    if (Handle == INVALID_HANDLE_VALUE) {
        return FailError(Resize, "The drive can't be opened", GetLastError());
    }
    Problem = ExtRepairProblem(Handle);
    CloseHandle(Handle);
    if (Problem && Resize->FsSize <= Resize->VolumeSize) {
        return Fail(Resize, Problem);
    }

    /* the computer must not go to sleep in the middle */
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
    rc = RunSteps(Resize, Size);
    SetThreadExecutionState(ES_CONTINUOUS);
    if (!rc) {
        CHAR Message[RESIZE_TEXT];

        /* what is true now, whatever was done */
        lstrcpynA(Message, Resize->Message, RESIZE_TEXT);
        Ext2ResizeQuerySizes(Resize);
        lstrcpynA(Resize->Message, Message, RESIZE_TEXT);
        return FALSE;
    }
    return Ext2ResizeQuerySizes(Resize);
}

BOOL Ext2ResizeOnlyFilesystem(PEXT2_RESIZE Resize, ULONGLONG Size)
{
    HANDLE      Handle;
    const char  *Problem;
    BOOL        rc;

    if (!Ext2ResizeQuerySizes(Resize)) {
        return FALSE;
    }
    if (Resize->FsSize > Resize->VolumeSize) {
        return Fail(Resize, "The partition is smaller than its filesystem.");
    }
    if (Size && Resize->FsSize <= Size) {
        return TRUE;
    }
    Handle = OpenVolume(Resize, FALSE);
    if (Handle == INVALID_HANDLE_VALUE) {
        return FailError(Resize, "The drive can't be opened", GetLastError());
    }
    Problem = ExtRepairProblem(Handle);
    CloseHandle(Handle);
    if (Problem) {
        return Fail(Resize, Problem);
    }

    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
    rc = ResizeFilesystem(Resize, Size);
    SetThreadExecutionState(ES_CONTINUOUS);
    if (rc && Size && Ext2ResizeQuerySizes(Resize) && Resize->FsSize > Size) {
        return Fail(Resize, "The filesystem doesn't have the expected size.");
    }
    return rc;
}
