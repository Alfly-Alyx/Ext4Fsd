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
#define FVE_FILE_BLOCKS     0x40000             /* its files are small, don't read a huge one */

/* 4967d63b-2e29-4ad8-8399-f6a339e3d001, BitLocker To Go */
static const UCHAR FveToGo[16] = { 0x3b, 0xd6, 0x67, 0x49, 0x29, 0x2e, 0xd8, 0x4a,
                                   0x83, 0x99, 0xf6, 0xa3, 0x39, 0xe3, 0xd0, 0x01 };

/* 92a84d3b-dd80-4d0e-9e4e-b1e3284eaed8, the same if only the used space was encrypted */
static const UCHAR FveToGoUsed[16] = { 0x3b, 0x4d, 0xa8, 0x92, 0x80, 0xdd, 0x0e, 0x4d,
                                       0x9e, 0x4e, 0xb1, 0xe3, 0x28, 0x4e, 0xae, 0xd8 };

typedef struct _FVE_AREA {
    ULONGLONG   First;                          /* blocks of the file system */
    ULONG       Count;                          /* 0: outside of it */
    ULONG       Reserved;                       /* how many are bad blocks, or in its files */
} FVE_AREA, *PFVE_AREA;

/* FUNCTIONS ***************************************************************/

/* read a part of the volume from the disk, below BitLocker. The device is only
   opened for its attributes, so no file system is mounted on it. STATUS_NOT_SUPPORTED if
   the volume isn't a part of one disk, which can't have BitLocker */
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
    if (Status == STATUS_INSUFFICIENT_RESOURCES || Status == STATUS_IO_TIMEOUT)
        return Status;
    if (!NT_SUCCESS(Status))
        return STATUS_NOT_SUPPORTED;
    if (Extents.NumberOfDiskExtents != 1)
        return STATUS_NOT_SUPPORTED;

    Status = RtlStringCbPrintfW(Name, sizeof(Name), L"\\Device\\Harddisk%u\\Partition0",
                                Extents.Extents[0].DiskNumber);
    if (!NT_SUCCESS(Status))
        return Status;
    RtlInitUnicodeString(&Path, Name);
    Status = IoGetDeviceObjectPointer(&Path, FILE_READ_ATTRIBUTES, &FileObject, &Disk);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        return STATUS_NOT_SUPPORTED;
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
        else if (Status == STATUS_NOT_SUPPORTED)
            Status = STATUS_UNSUCCESSFUL;       /* of the disk, it says nothing */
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

/* a file that isn't in the tree of the volume, only to find its blocks */
static PEXT2_MCB
Ext2OpenFveInode(PEXT2_VCB Vcb, ULONG Number)
{
    UNICODE_STRING  Name = RTL_CONSTANT_STRING(L"FVE");
    PEXT2_MCB       Mcb;

    if (Number != EXT2_ROOT_INO && Number < EXT4_GOOD_OLD_FIRST_INO)
        return NULL;
    if (Number > INODES_COUNT)
        return NULL;

    Mcb = Ext2AllocateMcb(Vcb, &Name, NULL, FILE_ATTRIBUTE_NORMAL);
    if (!Mcb)
        return NULL;
    Mcb->Inode.i_ino = Number;
    Mcb->Inode.i_sb = &Vcb->sb;
    if (!Ext2LoadInode(Vcb, &Mcb->Inode) || !Mcb->Inode.i_nlink) {
        Ext2FreeMcb(Vcb, Mcb);
        return NULL;
    }

    return Mcb;
}

static VOID
Ext2CountFveBlocks(PFVE_AREA Areas, ULONGLONG Block, ULONG Number)
{
    ULONGLONG   First, Last;
    ULONG       i;

    for (i = 0; i < FVE_AREAS; i++) {
        First = max(Areas[i].First, Block);
        Last = min(Areas[i].First + Areas[i].Count, Block + Number);
        if (First < Last)
            Areas[i].Reserved += (ULONG)(Last - First);
    }
}

/* count the blocks of a file that are in the areas. Blocks that were never written count
   too, they belong to the file */
static VOID
Ext2CountFileBlocks(PEXT2_IRP_CONTEXT IrpContext, PEXT2_VCB Vcb, PFVE_AREA Areas,
                    PEXT2_MCB Mcb)
{
    struct ext4_ext_path   *Path;
    struct ext4_extent     *Extent;
    ULONGLONG               Total = (Mcb->Inode.i_size + BLOCK_SIZE - 1) >> BLOCK_BITS;
    ULONG                   Index = 0, Block, Number, First;

    if (Total > FVE_FILE_BLOCKS)
        return;

    while (Index < Total) {
        Block = 0;
        Number = 1;
        if (IsFlagOn(Mcb->Inode.i_flags, EXT4_EXTENTS_FL)) {
            Path = ext4_find_extent(&Mcb->Inode, Index, NULL, 0);
            if (IS_ERR(Path))
                return;
            Extent = Path[ext_depth(&Mcb->Inode)].p_ext;
            if (Extent) {
                First = le32_to_cpu(Extent->ee_block);
                if (Index >= First && Index - First < ext4_ext_get_actual_len(Extent)) {
                    Block = (ULONG)ext4_ext_pblock(Extent) + Index - First;
                    Number = ext4_ext_get_actual_len(Extent) - (Index - First);
                }
            }
            ext4_ext_drop_refs(Path);
            kfree(Path);
        } else {
            if (!NT_SUCCESS(Ext2MapIndirect(IrpContext, Vcb, Mcb, Index, FALSE, &Block, &Number)))
                return;
            if (!Number)
                Number = 1;
        }
        if (Number > Total - Index)
            Number = (ULONG)Total - Index;
        if (Block)
            Ext2CountFveBlocks(Areas, Block, Number);
        Index += Number;
    }
}

/* find a name in a directory, or count the blocks of all files of BitLocker in it.
   Returns the number of the inode, or 0 */
static ULONG
Ext2ScanFveDirectory(PEXT2_IRP_CONTEXT IrpContext, PEXT2_VCB Vcb, ULONG Directory,
                     const CHAR *Name, PFVE_AREA Areas)
{
    PEXT2_MCB                   Mcb, File;
    struct buffer_head         *Buffer;
    struct ext3_dir_entry_2    *Entry;
    ULONG                       Blocks, Block, Offset, Length, Found = 0;
    ULONG                       NameLength = (ULONG)strlen(Name);
    int                         Error;

    Mcb = Ext2OpenFveInode(Vcb, Directory);
    if (!Mcb)
        return 0;
    if (!S_ISDIR(Mcb->Inode.i_mode) || IsFlagOn(Mcb->Inode.i_flags, EXT4_INLINE_DATA_FL))
        goto out;

    Blocks = (ULONG)min(Mcb->Inode.i_size >> BLOCK_BITS, 0x10000);
    for (Block = 0; Block < Blocks && !Found; Block++) {

        Error = 0;
        Buffer = ext3_bread(IrpContext, &Mcb->Inode, Block, &Error);
        if (!Buffer)
            break;

        for (Offset = 0; Offset + 8 <= BLOCK_SIZE && !Found; Offset += Length) {
            Entry = (struct ext3_dir_entry_2 *)(Buffer->b_data + Offset);
            Length = ext3_rec_len_from_disk(Entry->rec_len);
            if (Length < 8 || (Length & 3) || Length > BLOCK_SIZE - Offset ||
                Entry->name_len > Length - 8)
                break;
            if (!Entry->inode || Entry->name_len < NameLength ||
                !RtlEqualMemory(Entry->name, Name, NameLength))
                continue;
            if (!Areas) {
                if (Entry->name_len == NameLength)
                    Found = Entry->inode;
                continue;
            }
            File = Ext2OpenFveInode(Vcb, Entry->inode);
            if (File) {
                /* a second name could be changed without this one */
                if (S_ISREG(File->Inode.i_mode) && File->Inode.i_nlink == 1 &&
                    !IsFlagOn(File->Inode.i_flags, EXT4_INLINE_DATA_FL))
                    Ext2CountFileBlocks(IrpContext, Vcb, Areas, File);
                Ext2FreeMcb(Vcb, File);
            }
        }
        brelse(Buffer);
    }

out:
    Ext2FreeMcb(Vcb, Mcb);

    return Found;
}

/* TRUE for a file that BitLocker uses to keep its places. If Folder is set, also for
   the directory of these files. Programs must not change them: their blocks belong
   to BitLocker, and would be given to other files */
BOOLEAN
Ext2IsBitLockerFile(PEXT2_MCB Mcb, BOOLEAN Folder)
{
    UNICODE_STRING  Home = RTL_CONSTANT_STRING(L"System Volume Information");
    UNICODE_STRING  Prefix = RTL_CONSTANT_STRING(L"FVE2.");

    if (Folder && Mcb->Parent && IsMcbRoot(Mcb->Parent) &&
        RtlEqualUnicodeString(&Mcb->ShortName, &Home, TRUE))
        return TRUE;

    return Mcb->Parent && Mcb->Parent->Parent && IsMcbRoot(Mcb->Parent->Parent) &&
           RtlEqualUnicodeString(&Mcb->Parent->ShortName, &Home, TRUE) &&
           RtlPrefixUnicodeString(&Prefix, &Mcb->ShortName, TRUE);
}

/* TRUE if the volume is encrypted by BitLocker, and if the file system could use the
   places that BitLocker keeps for itself. Also if that can't be found out. They have to be in the list of bad blocks
   (inode 1), as "format" does it, or in the files where BitLocker keeps them after it
   has moved them. They are read again at every mount, because BitLocker can move them.
   Must be called before the journal is recovered */
BOOLEAN
Ext2IsBitLockerUnsafe(PEXT2_IRP_CONTEXT IrpContext, PEXT2_VCB Vcb)
{
    FVE_AREA        Areas[FVE_AREAS] = { 0 };
    PUCHAR          Header;
    struct inode    Inode = { 0 };
    ULONGLONG       Copies[FVE_COPIES], Start;
    ULONG           Table, Sectors, Folder, Budget = 4096, i;
    BOOLEAN         Unsafe = TRUE;
    NTSTATUS        Status;

    PAGED_CODE();

    Header = Ext2AllocatePool(NonPagedPool, FVE_HEADER_SIZE, 'BLVE');
    if (!Header)
        return TRUE;

    Status = Ext2ReadBelowVolume(Vcb, 0, Header);
    if (!NT_SUCCESS(Status)) {
        Unsafe = Status != STATUS_NOT_SUPPORTED;
        goto out;
    }

    if (RtlEqualMemory(Header + 3, "-FVE-FS-", 8))
        Table = 176;
    else if (RtlEqualMemory(Header + 424, FveToGo, sizeof(FveToGo)) ||
             RtlEqualMemory(Header + 424, FveToGoUsed, sizeof(FveToGoUsed)))
        Table = 440;
    else {
        Unsafe = FALSE;
        goto out;
    }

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

    for (i = 0; i < FVE_AREAS; i++) {
        if (Areas[i].Reserved < Areas[i].Count)
            break;
    }
    if (i < FVE_AREAS) {
        Folder = Ext2ScanFveDirectory(IrpContext, Vcb, EXT2_ROOT_INO,
                                      "System Volume Information", NULL);
        if (Folder)
            Ext2ScanFveDirectory(IrpContext, Vcb, Folder, "FVE2.", Areas);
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
