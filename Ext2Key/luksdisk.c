/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             luksdisk.c
 * PURPOSE:          Direct access to a volume of Windows, see luksdisk.h.
 */

#include "luksdisk.h"
#include <winioctl.h>
#include <bcrypt.h>
#include <string.h>

#define DISK_BUFFER     (1024 * 1024)
#define LOCK_RETRIES    25

static DWORD
Control(HANDLE Handle, DWORD Code, PVOID Out, DWORD Size)
{
    DWORD Bytes;

    return DeviceIoControl(Handle, Code, NULL, 0, Out, Size, &Bytes, NULL) ?
           ERROR_SUCCESS : GetLastError();
}

/* the buffer has to be aligned, the disk is read and written without the cache */
static int
DiskTransfer(struct lk_volume_disk *d, unsigned long long offset, PUCHAR data, size_t size,
             BOOL write)
{
    LARGE_INTEGER   Position;
    DWORD           Part, Bytes;

    Position.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(d->handle, Position, NULL, FILE_BEGIN)) {
        d->error = GetLastError();
        return 1;
    }
    for (; size; size -= Part, data += Part) {
        BOOL Done;

        Part = size < DISK_BUFFER ? (DWORD)size : DISK_BUFFER;
        if (write)
            memcpy(d->buffer, data, Part);
        Done = write ? WriteFile(d->handle, d->buffer, Part, &Bytes, NULL) :
                       ReadFile(d->handle, d->buffer, Part, &Bytes, NULL);
        if (!Done || Bytes != Part) {
            d->error = Done ? (write ? ERROR_WRITE_FAULT : ERROR_HANDLE_EOF) : GetLastError();
            return 1;
        }
        if (!write)
            memcpy(data, d->buffer, Part);
    }
    return 0;
}

static int
DiskRead(void *context, unsigned long long offset, void *data, size_t size)
{
    return DiskTransfer((struct lk_volume_disk *)context, offset, (PUCHAR)data, size, FALSE);
}

static int
DiskWrite(void *context, unsigned long long offset, const void *data, size_t size)
{
    return DiskTransfer((struct lk_volume_disk *)context, offset, (PUCHAR)data, size, TRUE);
}

static int
DiskFlush(void *context)
{
    struct lk_volume_disk *d = (struct lk_volume_disk *)context;

    if (FlushFileBuffers(d->handle))
        return 0;
    d->error = GetLastError();
    /* some disks have no cache */
    return d->error != ERROR_INVALID_FUNCTION && d->error != ERROR_NOT_SUPPORTED;
}

static int
DiskRandom(void *context, void *data, size_t size)
{
    NTSTATUS Status = BCryptGenRandom(NULL, (PUCHAR)data, (ULONG)size,
                                      BCRYPT_USE_SYSTEM_PREFERRED_RNG);

    if (Status < 0)
        ((struct lk_volume_disk *)context)->error = ERROR_GEN_FAILURE;
    return Status < 0;
}

/* BitLocker keeps its metadata at fixed places inside of the volume, and refuses to have
   anything else written there. An unlocked volume doesn't look different: only the disk
   below it tells. In doubt the volume is refused */
static DWORD
CheckBitLocker(struct lk_volume_disk *d, DWORD Sector)
{
    /* 4967d63b-2e29-4ad8-8399-f6a339e3d001 and 92a84d3b-dd80-4d0e-9e4e-b1e3284eaed8 (only
       the used space is encrypted), in the first sector of BitLocker To Go */
    static const UCHAR      ToGo[2][16] = {
        { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A,
          0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 },
        { 0x3B, 0x4D, 0xA8, 0x92, 0x80, 0xDD, 0x0E, 0x4D,
          0x9E, 0x4E, 0xB1, 0xE3, 0x28, 0x4E, 0xAE, 0xD8 } };
    VOLUME_DISK_EXTENTS     Extents;
    LARGE_INTEGER           Position;
    WCHAR                   Name[40];
    HANDLE                  Disk;
    DWORD                   Bytes, rc;

    rc = Control(d->handle, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, &Extents, sizeof(Extents));
    /* a volume of another program, that isn't on a disk, can't have BitLocker */
    if (rc == ERROR_INVALID_FUNCTION || rc == ERROR_NOT_SUPPORTED)
        return ERROR_SUCCESS;
    if (rc)
        return rc == ERROR_MORE_DATA ? ERROR_NOT_SUPPORTED : rc;
    if (Extents.NumberOfDiskExtents != 1)
        return ERROR_NOT_SUPPORTED;

    wsprintfW(Name, L"\\\\.\\PhysicalDrive%u", Extents.Extents[0].DiskNumber);
    Disk = CreateFileW(Name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL);
    if (Disk == INVALID_HANDLE_VALUE)
        return GetLastError();
    Position = Extents.Extents[0].StartingOffset;
    if (!SetFilePointerEx(Disk, Position, NULL, FILE_BEGIN) ||
        !ReadFile(Disk, d->buffer, Sector, &Bytes, NULL))
        rc = GetLastError();
    else if (Bytes != Sector)
        rc = ERROR_HANDLE_EOF;
    else if (!memcmp(d->buffer + 3, "-FVE-FS-", 8) ||
             !memcmp(d->buffer + 424, ToGo[0], 16) || !memcmp(d->buffer + 424, ToGo[1], 16))
        rc = ERROR_NOT_SUPPORTED;
    CloseHandle(Disk);
    return rc;
}

DWORD
lk_open_disk(struct lk_volume_disk *d, PCWSTR Path, BOOL Write)
{
    GET_LENGTH_INFORMATION  Length;
    DISK_GEOMETRY           Geometry;
    UCHAR                   First[4096];
    DWORD                   rc;
    int                     i;

    ZeroMemory(d, sizeof(*d));
    d->handle = CreateFileW(Path, GENERIC_READ | (Write ? GENERIC_WRITE : 0),
                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                            FILE_FLAG_NO_BUFFERING, NULL);
    if (d->handle == INVALID_HANDLE_VALUE) {
        d->handle = NULL;
        return GetLastError();
    }
    d->buffer = (PUCHAR)VirtualAlloc(NULL, DISK_BUFFER, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    rc = d->buffer ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;

    if (!rc && Write) {
        rc = Control(d->handle, IOCTL_DISK_IS_WRITABLE, NULL, 0);
        if (rc != ERROR_WRITE_PROTECT)
            rc = ERROR_SUCCESS;
        /* never forced: open files would lose what is written to them */
        for (i = 0; !rc && i < LOCK_RETRIES; i++) {
            rc = Control(d->handle, FSCTL_LOCK_VOLUME, NULL, 0);
            if (!rc)
                break;
            if (i + 1 < LOCK_RETRIES) {
                rc = ERROR_SUCCESS;
                Sleep(200);
            }
        }
        d->locked = !rc;
    }
    if (!rc)
        rc = Control(d->handle, IOCTL_DISK_GET_DRIVE_GEOMETRY, &Geometry, sizeof(Geometry));
    /* once it is locked, BitLocker can't be turned on any more */
    if (!rc)
        rc = CheckBitLocker(d, Geometry.BytesPerSector);
    /* before the first write, or the driver could write its own data later */
    if (!rc && Write)
        rc = Control(d->handle, FSCTL_DISMOUNT_VOLUME, NULL, 0);
    if (!rc)
        rc = Control(d->handle, IOCTL_DISK_GET_LENGTH_INFO, &Length, sizeof(Length));
    if (!rc) {
        Control(d->handle, FSCTL_ALLOW_EXTENDED_DASD_IO, NULL, 0);
        d->disk.read = DiskRead;
        d->disk.write = DiskWrite;
        d->disk.flush = DiskFlush;
        d->disk.random = DiskRandom;
        d->disk.context = d;
        d->disk.size = (unsigned long long)Length.Length.QuadPart;
        d->disk.sector = Geometry.BytesPerSector;
        /* locked by BitLocker */
        if (DiskTransfer(d, 0, First, sizeof(First), FALSE))
            rc = d->error;
        else if (!memcmp(First + 3, "-FVE-FS-", 8))
            rc = ERROR_NOT_SUPPORTED;
    }
    if (rc)
        lk_close_disk(d);
    else if (Write)
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
    return rc;
}

/* what is there now is only recognized after another dismount */
void
lk_close_disk(struct lk_volume_disk *d)
{
    if (d->handle) {
        if (d->locked) {
            Control(d->handle, FSCTL_DISMOUNT_VOLUME, NULL, 0);
            Control(d->handle, FSCTL_UNLOCK_VOLUME, NULL, 0);
            SetThreadExecutionState(ES_CONTINUOUS);
        }
        CloseHandle(d->handle);
    }
    if (d->buffer)
        VirtualFree(d->buffer, 0, MEM_RELEASE);
    d->handle = NULL;
    d->buffer = NULL;
    d->locked = FALSE;
}
