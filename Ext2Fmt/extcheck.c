/*
 * extcheck.c: a test that is done before e2fsck repairs a volume.
 *
 * It is used by uext.dll and by Ext2Mgr.exe. The place of an inode
 * table is tested like in ext2fs_check_desc() in e2fsprogs.
 */

#include <windows.h>
#include <winioctl.h>
#include <string.h>
#include "extcheck.h"

#define CHUNK           65536
#define ALIGNMENT       4096        /* the largest size of a sector */

#define INCOMPAT_JOURNAL_DEV    0x0008
#define INCOMPAT_META_BG        0x0010
#define INCOMPAT_64BIT          0x0080
#define INCOMPAT_FLEX_BG        0x0200

#define RAID_MAGIC              0xa92b4efc

typedef struct _GEOMETRY {
    ULONGLONG   Blocks;
    ULONGLONG   Groups;
    ULONG       First;              /* the block with the superblock */
    ULONG       BlockSize;
    ULONG       GroupSize;          /* in blocks */
    ULONG       TableSize;          /* inode table of a group, in blocks */
    ULONG       DescriptorSize;
    ULONG       Incompat;
} GEOMETRY;

static ULONG Get16(const UCHAR *p)
{
    return p[0] | (p[1] << 8);
}

static ULONG Get32(const UCHAR *p)
{
    return Get16(p) | (Get16(p + 2) << 16);
}

/* Buffer has CHUNK + ALIGNMENT bytes, returns where the data is or NULL */
static PUCHAR ReadVolume(HANDLE Volume, PUCHAR Buffer, ULONGLONG Offset,
                         ULONG Length)
{
    LARGE_INTEGER   Position;
    ULONG           Skip = (ULONG)(Offset % ALIGNMENT);
    DWORD           Bytes;

    Position.QuadPart = (LONGLONG)(Offset - Skip);
    Length = (Skip + Length + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    if (!SetFilePointerEx(Volume, Position, NULL, FILE_BEGIN) ||
        !ReadFile(Volume, Buffer, Length, &Bytes, NULL) || Bytes != Length) {
        return NULL;
    }
    return Buffer + Skip;
}

static BOOL ReadGeometry(const UCHAR *Super, GEOMETRY *Geometry)
{
    ULONG InodeSize, Inodes;

    memset(Geometry, 0, sizeof(*Geometry));
    if (Get16(Super + 56) != 0xEF53 || Get32(Super + 24) > 6) {
        return FALSE;
    }
    Geometry->Incompat = Get32(Super + 96);
    Geometry->First = Get32(Super + 20);
    Geometry->BlockSize = 1024 << Get32(Super + 24);
    Geometry->GroupSize = Get32(Super + 32);
    Geometry->Blocks = Get32(Super + 4);
    Geometry->DescriptorSize = 32;
    if (Geometry->Incompat & INCOMPAT_64BIT) {
        Geometry->Blocks |= (ULONGLONG)Get32(Super + 336) << 32;
        Geometry->DescriptorSize = Get16(Super + 254);
    }
    Inodes = Get32(Super + 40);
    InodeSize = Get32(Super + 76) ? Get16(Super + 88) : 128;

    if (Geometry->GroupSize == 0 || Inodes == 0 ||
        InodeSize < 128 || InodeSize > Geometry->BlockSize ||
        Geometry->First > 1 || Geometry->Blocks <= Geometry->First ||
        Geometry->DescriptorSize < 32 || Geometry->DescriptorSize > 1024 ||
        (Geometry->DescriptorSize & (Geometry->DescriptorSize - 1)) != 0) {
        return FALSE;
    }
    Geometry->TableSize = (ULONG)(((ULONGLONG)Inodes * InodeSize +
                                   Geometry->BlockSize - 1) /
                                  Geometry->BlockSize);
    Geometry->Groups = (Geometry->Blocks - Geometry->First +
                        Geometry->GroupSize - 1) / Geometry->GroupSize;
    return TRUE;
}

/*
 * Are the places in the descriptors that start at Block possible? Returns TRUE
 * if all inode tables are, Bitmaps is FALSE if a bitmap is not.
 */
static BOOL CheckDescriptors(HANDLE Volume, PUCHAR Buffer,
                             const GEOMETRY *Geometry, ULONGLONG Block,
                             PBOOL Bitmaps)
{
    ULONGLONG   Group, First, Last, Place[3];
    ULONG       InChunk = CHUNK / Geometry->DescriptorSize, i;
    PUCHAR      p = NULL;

    *Bitmaps = TRUE;

    for (Group = 0; Group < Geometry->Groups; Group++) {

        if (Group % InChunk == 0) {
            i = InChunk;
            if (Geometry->Groups - Group < InChunk) {
                i = (ULONG)(Geometry->Groups - Group);
            }
            p = ReadVolume(Volume, Buffer, Block * Geometry->BlockSize +
                           Group * Geometry->DescriptorSize,
                           i * Geometry->DescriptorSize);
            if (p == NULL) {
                return FALSE;
            }
        }

        First = Geometry->First;
        Last = Geometry->Blocks - 1;
        if (!(Geometry->Incompat & INCOMPAT_FLEX_BG)) {
            First += Group * Geometry->GroupSize;
            if (Group != Geometry->Groups - 1) {
                Last = First + Geometry->GroupSize - 1;
            }
        }

        /* block bitmap, inode bitmap, inode table */
        for (i = 0; i < 3; i++) {
            Place[i] = Get32(p + i * 4);
            if (Geometry->DescriptorSize >= 64) {
                Place[i] |= (ULONGLONG)Get32(p + 32 + i * 4) << 32;
            }
            if (Place[i] < First || Place[i] > Last ||
                Place[i] == Geometry->First) {
                if (i == 2) {
                    return FALSE;
                }
                *Bitmaps = FALSE;
            }
        }
        if (Place[2] + Geometry->TableSize - 1 > Last) {
            return FALSE;
        }
        if (Place[0] == Place[1]) {
            *Bitmaps = FALSE;
        }
        p += Geometry->DescriptorSize;
    }
    return TRUE;
}

/*
 * The group descriptors contain the places of the inodes. If they are damaged
 * e2fsck uses the first backup. Without a valid backup, a small volume with
 * only one block group has none, "e2fsck -y" makes new and empty tables, and
 * all files in these groups are lost. This returns FALSE in this case.
 */
static BOOL CanFindInodes(HANDLE Volume, PUCHAR Buffer)
{
    GEOMETRY    Geometry, Backup;
    ULONGLONG   Block;
    PUCHAR      Super;
    BOOL        Tables, Bitmaps, Ignored, rc;

    Super = ReadVolume(Volume, Buffer, 1024, 1024);
    if (Super == NULL || !ReadGeometry(Super, &Geometry) ||
        (Geometry.Incompat & (INCOMPAT_JOURNAL_DEV | INCOMPAT_META_BG))) {
        return TRUE;
    }

    Tables = CheckDescriptors(Volume, Buffer, &Geometry,
                              (ULONGLONG)Geometry.First + 1, &Bitmaps);
    if (Tables && Bitmaps) {
        return TRUE;
    }

    /*
     * e2fsck only tries the backup in the second group. If there is none it
     * goes on with the first descriptors, and it makes new bitmaps without
     * losing files. But if the superblock of the backup is valid, it uses the
     * descriptors after it even if these are damaged.
     */
    rc = Tables;
    if (Geometry.Groups > 1) {
        Block = (ULONGLONG)Geometry.First + Geometry.GroupSize;
        Super = ReadVolume(Volume, Buffer, Block * Geometry.BlockSize, 1024);
        if (Super == NULL) {
            rc = FALSE;
        } else if (Get16(Super + 56) == 0xEF53) {
            rc = ReadGeometry(Super, &Backup) &&
                 Backup.BlockSize == Geometry.BlockSize &&
                 Backup.GroupSize == Geometry.GroupSize &&
                 CheckDescriptors(Volume, Buffer, &Backup, Block + 1, &Ignored);
        }
    }

    return rc;
}

/* a superblock of Linux RAID, version 1.0, 1.1 or 1.2 */
static BOOL IsRaid1(const UCHAR *p, ULONGLONG Offset)
{
    return p != NULL && Get32(p) == RAID_MAGIC && Get32(p + 4) == 1 &&
           (Get32(p + 144) | (ULONGLONG)Get32(p + 148) << 32) == Offset / 512;
}

/*
 * A member of a RAID, an LVM volume or an encrypted volume can still have the
 * superblock of an older ext filesystem, "mdadm --metadata=1.2" doesn't touch
 * the first 4 KB. A mirror that has the RAID superblock at the end looks like
 * an ext volume, but if only one of the disks is repaired they get different.
 * Linux doesn't use such volumes either.
 */
static BOOL IsMember(HANDLE Volume, PUCHAR Buffer, BOOL *Unknown)
{
    GET_LENGTH_INFORMATION  Length;
    ULONGLONG               Offset;
    PUCHAR                  p;
    DWORD                   Bytes;

    *Unknown = TRUE;
    p = ReadVolume(Volume, Buffer, 0, 1024);
    if (p == NULL) {
        return FALSE;
    }
    if (memcmp(p, "LUKS\xba\xbe", 6) == 0 || IsRaid1(p, 0) ||
        (memcmp(p, "LABELONE", 8) == 0 && memcmp(p + 24, "LVM2 001", 8) == 0) ||
        (memcmp(p + 512, "LABELONE", 8) == 0 &&
         memcmp(p + 512 + 24, "LVM2 001", 8) == 0)) {
        return TRUE;
    }
    p = ReadVolume(Volume, Buffer, 4096, 512);
    if (p == NULL) {
        return FALSE;
    }
    *Unknown = FALSE;
    if (IsRaid1(p, 4096)) {
        return TRUE;
    }

    if (!DeviceIoControl(Volume, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length,
                         sizeof(Length), &Bytes, NULL) ||
        Length.Length.QuadPart < 0x20000) {
        return FALSE;
    }

    /* version 1.0, 8 to 12 KB before the end */
    Offset = ((ULONGLONG)Length.Length.QuadPart - 0x2000) & ~0xfffULL;
    if (IsRaid1(ReadVolume(Volume, Buffer, Offset, 512), Offset)) {
        return TRUE;
    }

    /* version 0.90, 64 to 128 KB before the end */
    Offset = ((ULONGLONG)Length.Length.QuadPart & ~0xffffULL) - 0x10000;
    p = ReadVolume(Volume, Buffer, Offset, 512);
    return p != NULL && Get32(p) == RAID_MAGIC && Get32(p + 4) == 0;
}

/*
 * The partition was made smaller, but not the filesystem. "e2fsck -y" stops
 * then, but it has written the journal before, and "e2fsck -n" can say that
 * there are no errors.
 */
static BOOL IsPartitionTooSmall(HANDLE Volume, PUCHAR Buffer)
{
    GET_LENGTH_INFORMATION  Length;
    GEOMETRY                Geometry;
    PUCHAR                  Super;
    DWORD                   Bytes;

    Super = ReadVolume(Volume, Buffer, 1024, 1024);
    return Super != NULL && ReadGeometry(Super, &Geometry) &&
           DeviceIoControl(Volume, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length,
                           sizeof(Length), &Bytes, NULL) &&
           Length.Length.QuadPart > 0 &&
           Geometry.Blocks >
           (ULONGLONG)Length.Length.QuadPart / Geometry.BlockSize;
}

const char *ExtRepairProblem(HANDLE Volume)
{
    static const char   CantRead[] =
                            "The start of this volume can't be read, so it is not known "
                            "what it contains.\r\nNothing was changed.";
    const char  *Problem = NULL;
    PUCHAR      Buffer;
    BOOL        Unknown;

    Buffer = (PUCHAR)VirtualAlloc(NULL, CHUNK + ALIGNMENT, MEM_COMMIT,
                                  PAGE_READWRITE);
    if (Buffer == NULL) {
        return CantRead;
    }

    if (IsMember(Volume, Buffer, &Unknown)) {
        Problem = "This volume belongs to a Linux RAID, to LVM, or it is "
                  "encrypted. A repair could\r\ndestroy it, so nothing was "
                  "changed. Use Linux to check it.";
    } else if (Unknown) {
        Problem = CantRead;
    } else if (IsPartitionTooSmall(Volume, Buffer)) {
        Problem = "The partition is smaller than the filesystem on it, so files "
                  "can be missing.\r\nNothing was changed. Give the partition "
                  "its old size again before you check it.";
    } else if (!CanFindInodes(Volume, Buffer)) {
        Problem = "The group descriptors of this volume are damaged and there "
                  "is no valid backup\r\nof them. The repair would remove the "
                  "files, so nothing was changed. Save the\r\nfiles with a "
                  "program for data recovery first.";
    }

    VirtualFree(Buffer, 0, MEM_RELEASE);

    return Problem;
}
