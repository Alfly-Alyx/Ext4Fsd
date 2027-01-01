/*
 * bitlocker.c: finds what BitLocker keeps for itself inside of a volume.
 *
 * An unlocked volume has the size of the partition, but some parts of it are
 * used by BitLocker: three copies of its metadata, and the place where it
 * stores the encrypted first sectors of the volume. These are 16 sectors, but
 * several megabytes with BitLocker To Go, because a small FAT filesystem with
 * a program to read the data is in front of the volume then. These parts read
 * as zeroes, and nothing but zeroes can be written to them. A filesystem that
 * doesn't know about them loses data there.
 *
 * Windows only tells NTFS, FAT and exFAT about these parts, so they are read
 * from the partition below BitLocker. The format is not documented by
 * Microsoft, see https://github.com/libyal/libbde for a description.
 */

#include <windows.h>
#include <winioctl.h>
#include <string.h>
#include "bitlocker.h"

#define FVE_SIGNATURE       "-FVE-FS-"
#define FVE_METADATA_SIZE   65536
#define FVE_COPIES          3
#define FVE_MAX_START       (64 * 1024 * 1024)

/* volume header, the first sector of the partition */
#define FVE_HEADER_OFFSETS      176     /* after the identifier */
#define FVE_TOGO_HEADER_OFFSETS 440     /* same for BitLocker To Go */

/* metadata block */
#define FVE_BLOCK_VERSION       10
#define FVE_BLOCK_START_SECTORS 28      /* sectors stored somewhere else */
#define FVE_BLOCK_OFFSETS       32      /* of the three copies */
#define FVE_BLOCK_START_OFFSET  56      /* where these sectors are */

/* {4967D63B-2E29-4AD8-8399-F6A339E3D001} */
static const UCHAR FveIdentifier[16] = {
    0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A,
    0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01
};

/* {92A84D3B-DD80-4D0E-9E4E-B1E3284EAED8}, if only the used space was encrypted */
static const UCHAR FveUsedIdentifier[16] = {
    0x3B, 0x4D, 0xA8, 0x92, 0x80, 0xDD, 0x0E, 0x4D,
    0x9E, 0x4E, 0xB1, 0xE3, 0x28, 0x4E, 0xAE, 0xD8
};

static BOOL IsIdentifier(const UCHAR *p)
{
    return memcmp(p, FveIdentifier, sizeof(FveIdentifier)) == 0 ||
           memcmp(p, FveUsedIdentifier, sizeof(FveUsedIdentifier)) == 0;
}

static ULONGLONG Get64(const UCHAR *p)
{
    ULONGLONG Value;

    memcpy(&Value, p, sizeof(Value));
    return Value;
}

static DWORD ReadAt(HANDLE Handle, ULONGLONG Offset, PUCHAR Buffer, DWORD Size)
{
    LARGE_INTEGER Position;
    DWORD Bytes;

    Position.QuadPart = (LONGLONG)Offset;
    if (!SetFilePointerEx(Handle, Position, NULL, FILE_BEGIN) ||
        !ReadFile(Handle, Buffer, Size, &Bytes, NULL)) {
        return GetLastError();
    }
    return Bytes == Size ? ERROR_SUCCESS : ERROR_HANDLE_EOF;
}

/*
 * A handle to the disk of the volume, and where the volume starts on it. It is
 * NULL without an error if the volume can't have BitLocker.
 */
static DWORD OpenDisk(HANDLE Volume, PHANDLE Disk, PULONGLONG Start)
{
    VOLUME_DISK_EXTENTS Extents;
    WCHAR Name[40];
    DWORD Bytes, rc;

    *Disk = NULL;

    /* BitLocker doesn't support volumes on more than one disk, and the volumes
       of other programs aren't on a disk */
    if (!DeviceIoControl(Volume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0,
                         &Extents, sizeof(Extents), &Bytes, NULL)) {
        rc = GetLastError();
        return rc == ERROR_MORE_DATA || rc == ERROR_INVALID_FUNCTION ||
               rc == ERROR_NOT_SUPPORTED || rc == ERROR_INVALID_PARAMETER ?
               ERROR_SUCCESS : rc;
    }
    if (Extents.NumberOfDiskExtents != 1) {
        return ERROR_SUCCESS;
    }

    *Start = (ULONGLONG)Extents.Extents[0].StartingOffset.QuadPart;
    wsprintfW(Name, L"\\\\.\\PhysicalDrive%u", Extents.Extents[0].DiskNumber);

    *Disk = CreateFileW(Name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL);
    if (*Disk == INVALID_HANDLE_VALUE) {
        *Disk = NULL;
        rc = GetLastError();
        return rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND ?
               ERROR_SUCCESS : rc;
    }
    return ERROR_SUCCESS;
}

static BOOL AddRange(MKEXT_RANGE *Ranges, uint32_t *Count, ULONGLONG Offset,
                     ULONGLONG Length, ULONGLONG VolumeSize, DWORD SectorSize)
{
    if (Offset == 0 || Offset % SectorSize || Length == 0 ||
        Length > FVE_MAX_START || Offset > VolumeSize ||
        Length > VolumeSize - Offset) {
        return FALSE;
    }

    Ranges[*Count].Offset = Offset;
    Ranges[*Count].Length = Length;
    (*Count)++;

    return TRUE;
}

static BOOL IsZero(const UCHAR *Buffer, DWORD Size)
{
    DWORD i;

    for (i = 0; i < Size; i++) {
        if (Buffer[i]) {
            return FALSE;
        }
    }
    return TRUE;
}

/* the partition starts with a volume header of BitLocker */
static DWORD ReadRanges(HANDLE Volume, HANDLE Disk, ULONGLONG Start,
                        const UCHAR *Offsets, ULONGLONG VolumeSize,
                        DWORD SectorSize, PUCHAR Buffer, MKEXT_RANGE *Ranges,
                        uint32_t *Count)
{
    UCHAR     Copies[FVE_COPIES * 8];
    ULONGLONG StartOffset = 0;
    DWORD     StartLength = 0, Sectors, i, rc;
    USHORT    Version;

    memcpy(Copies, Offsets, sizeof(Copies));

    /* this fails if the volume is locked */
    rc = ReadAt(Volume, 0, Buffer, SectorSize);
    if (rc) {
        return rc;
    }

    for (i = 0; i < FVE_COPIES; i++) {

        ULONGLONG Offset = Get64(Copies + i * 8);

        if (!AddRange(Ranges, Count, Offset, FVE_METADATA_SIZE, VolumeSize,
                      SectorSize)) {
            return ERROR_NOT_SUPPORTED;
        }

        rc = ReadAt(Disk, Start + Offset, Buffer, SectorSize);
        if (rc) {
            return rc;
        }

        memcpy(&Version, Buffer + FVE_BLOCK_VERSION, sizeof(Version));
        if (memcmp(Buffer, FVE_SIGNATURE, 8) || Version != 2 ||
            memcmp(Buffer + FVE_BLOCK_OFFSETS, Copies, sizeof(Copies))) {
            return ERROR_NOT_SUPPORTED;
        }

        memcpy(&Sectors, Buffer + FVE_BLOCK_START_SECTORS, sizeof(Sectors));
        if (Sectors == 0 || Sectors > FVE_MAX_START / SectorSize) {
            return ERROR_NOT_SUPPORTED;
        }
        if (i == 0) {
            StartOffset = Get64(Buffer + FVE_BLOCK_START_OFFSET);
            StartLength = Sectors * SectorSize;
        } else if (StartOffset != Get64(Buffer + FVE_BLOCK_START_OFFSET) ||
                   StartLength != Sectors * SectorSize) {
            return ERROR_NOT_SUPPORTED;
        }
    }

    if (!AddRange(Ranges, Count, StartOffset, StartLength, VolumeSize,
                  SectorSize)) {
        return ERROR_NOT_SUPPORTED;
    }

    /* if this isn't true then the layout is something unknown */
    for (i = 0; i < *Count; i++) {
        DWORD Done, Size;

        for (Done = 0; Done < (DWORD)Ranges[i].Length; Done += Size) {
            Size = (DWORD)Ranges[i].Length - Done;
            if (Size > BITLOCKER_BUFFER_SIZE) {
                Size = BITLOCKER_BUFFER_SIZE;
            }
            rc = ReadAt(Volume, Ranges[i].Offset + Done, Buffer, Size);
            if (rc) {
                return rc;
            }
            if (!IsZero(Buffer, Size)) {
                return ERROR_NOT_SUPPORTED;
            }
        }
    }

    return ERROR_SUCCESS;
}

/*
 * Ranges has room for BITLOCKER_MAX_RANGES, Buffer has BITLOCKER_BUFFER_SIZE
 * bytes and is page aligned. Count is 0 if the volume doesn't use BitLocker.
 * An error means that it does, or that it can't be found out, so that it can't
 * be written to safely.
 */
DWORD GetBitLockerRanges(HANDLE Volume, ULONGLONG VolumeSize, DWORD SectorSize,
                         PUCHAR Buffer, MKEXT_RANGE *Ranges, uint32_t *Count)
{
    HANDLE Disk;
    ULONGLONG Start;
    DWORD rc;

    *Count = 0;

    rc = OpenDisk(Volume, &Disk, &Start);
    if (rc || Disk == NULL) {
        return rc;
    }

    rc = ReadAt(Disk, Start, Buffer, SectorSize);
    if (rc == ERROR_SUCCESS) {

        const UCHAR *Offsets = NULL;

        if (IsIdentifier(Buffer + FVE_TOGO_HEADER_OFFSETS - sizeof(FveIdentifier))) {
            Offsets = Buffer + FVE_TOGO_HEADER_OFFSETS;
        } else if (memcmp(Buffer + 3, FVE_SIGNATURE, 8) == 0) {
            if (IsIdentifier(Buffer + FVE_HEADER_OFFSETS - sizeof(FveIdentifier))) {
                Offsets = Buffer + FVE_HEADER_OFFSETS;
            } else {
                rc = ERROR_NOT_SUPPORTED;
            }
        }

        if (Offsets) {
            rc = ReadRanges(Volume, Disk, Start, Offsets, VolumeSize,
                            SectorSize, Buffer, Ranges, Count);
        }
    }

    CloseHandle(Disk);
    return rc;
}
