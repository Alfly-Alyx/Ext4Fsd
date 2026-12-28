/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for Windows >= NT
 * FILE:             bitlocker.c
 * PURPOSE:          Volumes that are encrypted by BitLocker. It keeps its own
 *                   data at some places of the unlocked volume: they are read
 *                   as zeros, and writing there fails. A file system can only
 *                   be written if it never uses these places.
 * HOMEPAGE:         http://www.ext2fsd.com
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"
#include <ntddvol.h>
#include <ntstrsafe.h>

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, Ext2IsBitLockerUnsafe)
#endif

#define FVE_HEADER_SIZE     4096                /* a multiple of all sector sizes */
#define FVE_COPIES          3                   /* of its metadata */
#define FVE_COPY_SIZE       (64 * 1024)
#define FVE_AREAS           (FVE_COPIES + 1)    /* and the true first sectors of the volume */

/* 4967d63b-2e29-4ad8-8399-f6a339e3d001, BitLocker To Go */
static const UCHAR FveToGo[16] = { 0x3b, 0xd6, 0x67, 0x49, 0x29, 0x2e, 0xd8, 0x4a,
                                   0x83, 0x99, 0xf6, 0xa3, 0x39, 0xe3, 0xd0, 0x01 };

typedef struct _FVE_AREA {
    ULONGLONG   First;                          /* blocks of the file system */
    ULONG       Count;                          /* 0: outside of it */
    ULONG       Reserved;                       /* how many are bad blocks */
} FVE_AREA, *PFVE_AREA;

/* FUNCTIONS ***************************************************************/

/* read a part of the volume from the disk, below BitLocker. The device is only
   opened for its attributes, so no file system is mounted on it */
static NTSTATUS
Ext2ReadBelowVolume(PEXT2_VCB Vcb, ULONGLONG Offset, PVOID Buffer)
{
    VOLUME_DISK_EXTENTS Extents;
    ULONG               Size = sizeof(Extents);
    WCHAR               Name[48];
    UNICODE_STRING      Path;
    PFILE_OBJECT        FileObject = NULL;
    PDEVICE_OBJECT      Disk = NULL;
    LARGE_INTEGER       Position;
    IO_STATUS_BLOCK     IoStatus;
    KEVENT              Event;
    PIRP                Irp;
    NTSTATUS            Status;

    Status = Ext2DiskIoControl(Vcb->TargetDeviceObject,
                               IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                               NULL, 0, &Extents, &Size);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Extents.NumberOfDiskExtents != 1)
        return STATUS_NOT_SUPPORTED;

    Status = RtlStringCbPrintfW(Name, sizeof(Name), L"\\Device\\Harddisk%u\\Partition0",
                                Extents.Extents[0].DiskNumber);
    if (!NT_SUCCESS(Status))
        return Status;
    RtlInitUnicodeString(&Path, Name);
    Status = IoGetDeviceObjectPointer(&Path, FILE_READ_ATTRIBUTES, &FileObject, &Disk);
    if (!NT_SUCCESS(Status))
        return Status;

    Position.QuadPart = Extents.Extents[0].StartingOffset.QuadPart + Offset;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_READ, Disk, Buffer, FVE_HEADER_SIZE,
                                       &Position,
                                       &Event, &IoStatus);
    if (Irp) {
        SetFlag(IoGetNextIrpStackLocation(Irp)->Flags, SL_OVERRIDE_VERIFY_VOLUME);
        Status = IoCallDriver(Disk, Irp);
        if (Status == STATUS_PENDING) {
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = IoStatus.Status;
        }
        if (NT_SUCCESS(Status) && IoStatus.Information != FVE_HEADER_SIZE)
            Status = STATUS_END_OF_FILE;
    } else {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    ObDereferenceObject(FileObject);

    return Status;
}

/* count the bad blocks that are in the areas. Level 0: Block is a bad block, else it's
   a block of numbers */
static BOOLEAN
Ext2CountBadBlocks(PEXT2_VCB Vcb, PFVE_AREA Areas, ULONG Block, ULONG Level, PULONG Budget)
{
    PULONG  Blocks;
    BOOLEAN Good = TRUE;
    ULONG   i;

    if (!Block)
        return TRUE;

    if (!Level) {
        for (i = 0; i < FVE_AREAS; i++) {
            if (Block >= Areas[i].First && Block < Areas[i].First + Areas[i].Count)
                Areas[i].Reserved++;
        }
        return TRUE;
    }

    /* a damaged list could be endless */
    if (Block >= TOTAL_BLOCKS || !*Budget)
        return FALSE;
    (*Budget)--;

    Blocks = Ext2AllocatePool(PagedPool, BLOCK_SIZE, 'BLVE');
    if (!Blocks)
        return FALSE;
    if (Ext2LoadBuffer(NULL, Vcb, (LONGLONG)Block << BLOCK_BITS, BLOCK_SIZE, Blocks)) {
        for (i = 0; i < BLOCK_SIZE / sizeof(ULONG) && Good; i++)
            Good = Ext2CountBadBlocks(Vcb, Areas, Blocks[i], Level - 1, Budget);
    } else {
        Good = FALSE;
    }
    Ext2FreePool(Blocks, 'BLVE');

    return Good;
}

static BOOLEAN
Ext2SetFveArea(PEXT2_VCB Vcb, PFVE_AREA Area, ULONGLONG Start, ULONGLONG Size)
{
    ULONGLONG   Length = Vcb->PartitionInformation.PartitionLength.QuadPart, End;

    if (!Start || Start >= Length || !Size || Size > Length - Start || (Start & (SECTOR_SIZE - 1)))
        return FALSE;

    End = (Start + Size + BLOCK_SIZE - 1) >> BLOCK_BITS;
    if (End > TOTAL_BLOCKS)
        End = TOTAL_BLOCKS;
    Area->First = Start >> BLOCK_BITS;
    Area->Count = End > Area->First ? (ULONG)(End - Area->First) : 0;

    return TRUE;
}

/* TRUE if the volume is encrypted by BitLocker, and if the file system could use the
   places that BitLocker keeps for itself. They have to be in the list of bad blocks
   (inode 1), as "format" does it. Must be called before the journal is recovered */
BOOLEAN
Ext2IsBitLockerUnsafe(PEXT2_VCB Vcb)
{
    FVE_AREA        Areas[FVE_AREAS] = { 0 };
    PUCHAR          Header;
    struct inode    Inode = { 0 };
    ULONGLONG       Copies[FVE_COPIES], Start;
    ULONG           Table, Sectors, Budget = 4096, i;
    BOOLEAN         Unsafe = FALSE;

    PAGED_CODE();

    Header = Ext2AllocatePool(NonPagedPool, FVE_HEADER_SIZE, 'BLVE');
    if (!Header)
        return FALSE;

    /* not possible for a volume that isn't on a disk, which can't have BitLocker */
    if (!NT_SUCCESS(Ext2ReadBelowVolume(Vcb, 0, Header)))
        goto out;

    if (RtlEqualMemory(Header + 3, "-FVE-FS-", 8))
        Table = 176;
    else if (RtlEqualMemory(Header + 424, FveToGo, sizeof(FveToGo)))
        Table = 440;
    else
        goto out;

    Unsafe = TRUE;
    RtlCopyMemory(Copies, Header + Table, sizeof(Copies));
    for (i = 0; i < FVE_COPIES; i++) {
        if (!Ext2SetFveArea(Vcb, &Areas[i], Copies[i], FVE_COPY_SIZE))
            goto out;
    }

    /* the metadata says where the first sectors of the volume really are */
    for (i = 0; i < FVE_COPIES; i++) {
        if (NT_SUCCESS(Ext2ReadBelowVolume(Vcb, Copies[i], Header)) &&
            RtlEqualMemory(Header, "-FVE-FS-", 8))
            break;
    }
    if (i == FVE_COPIES)
        goto out;
    RtlCopyMemory(&Sectors, Header + 28, sizeof(Sectors));
    RtlCopyMemory(&Start, Header + 56, sizeof(Start));
    if (!Ext2SetFveArea(Vcb, &Areas[FVE_COPIES], Start, (ULONGLONG)Sectors * SECTOR_SIZE))
        goto out;

    /* the list of bad blocks never has extents */
    Inode.i_ino = EXT4_BAD_INO;
    Inode.i_sb = &Vcb->sb;
    if (!Ext2LoadInode(Vcb, &Inode) || IsFlagOn(Inode.i_flags, EXT4_EXTENTS_FL))
        goto out;

    for (i = 0; i < EXT4_N_BLOCKS; i++) {
        if (!Ext2CountBadBlocks(Vcb, Areas, Inode.i_block[i],
                                i < EXT2_NDIR_BLOCKS ? 0 : i - EXT2_NDIR_BLOCKS + 1, &Budget))
            goto out;
    }

    Unsafe = FALSE;
    for (i = 0; i < FVE_AREAS; i++) {
        if (Areas[i].Reserved < Areas[i].Count)
            Unsafe = TRUE;
    }

out:
    Ext2FreePool(Header, 'BLVE');

    return Unsafe;
}
