/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             move.c
 * PURPOSE:          Move the blocks of a file, used by defragmenters
 * HOMEPAGE:         http://www.ext2fsd.com
 * UPDATE HISTORY:
 */

/*
 * How it works
 *
 * FSCTL_MOVE_FILE is done in small steps. Each one is complete before the next
 * one starts, and nobody can read, write or resize the file in the meantime:
 *
 *    1. the new blocks are allocated,
 *    2. the data is copied from disk to disk. What is only in the cache stays
 *       there, and will be written later to the new blocks,
 *    3. the inode or the indirect blocks are modified to refer to the new blocks,
 *    4. the old blocks are freed.
 *
 * With a journal, 1, 3 and 4 are in the same transaction, and a commit flushes
 * the disk before it writes the commit block, so the data is always there first.
 * The old blocks are not allocated again before the commit.
 *
 * Without a journal, the disk is flushed after 2 and after 3, so both the old
 * and the new blocks have the data, and are allocated, while 3 is written. If
 * the machine stops in the middle, some blocks are allocated and not used, and
 * e2fsck frees them. An extent tree is never modified: a new one is written to
 * other blocks, and the change of the inode replaces the old one at once.
 */

/* INCLUDES *****************************************************************/

#include <ext2fs.h>

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

#define EXT2_MOVE_MAGIC         'VM2E'

/* how much is moved in one step, with the file locked */
#define EXT2_MOVE_STEP          (16UL * 1024 * 1024)

/* the disk head has to move between a read and a write, so use a large buffer */
#define EXT2_MOVE_BUFFER        (4UL * 1024 * 1024)
#define EXT2_MOVE_MIN_BUFFER    (64UL * 1024)

/* contiguous blocks that a file used before a step */
typedef struct _EXT2_MOVE_RUN {
    ULONG           Block;
    ULONG           Number;
} EXT2_MOVE_RUN, *PEXT2_MOVE_RUN;

typedef struct _EXT2_MOVE {

    PEXT2_IRP_CONTEXT   IrpContext;
    PEXT2_VCB           Vcb;
    PEXT2_MCB           Mcb;

    /* this step */
    ULONG               Vcn;
    ULONG               Lcn;
    ULONG               Number;

    /* where the blocks of an extent tree should go */
    ULONG               Hint;

    /* the old blocks */
    PEXT2_MOVE_RUN      Runs;
    ULONG               RunCount;

    PUCHAR              Buffer;
    ULONG               BufferSize;

} EXT2_MOVE, *PEXT2_MOVE;

NTSTATUS
Ext2GetVolumeBitmap(IN PEXT2_IRP_CONTEXT IrpContext);

NTSTATUS
Ext2MoveFile(IN PEXT2_IRP_CONTEXT IrpContext);

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, Ext2GetVolumeBitmap)
#pragma alloc_text(PAGE, Ext2MoveFile)
#endif

/* FUNCTIONS ***************************************************************/

/* These requests are only allowed on the volume, to an administrator */
static NTSTATUS
Ext2CheckVolumeRequest(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    OUT PEXT2_VCB *         VcbOut
)
{
    PEXT2_VCB       Vcb;
    PFILE_OBJECT    FileObject = IrpContext->FileObject;
    PEXT2_FCBVCB    Xcb;

    if (IsExt2FsDevice(IrpContext->DeviceObject)) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    Vcb = (PEXT2_VCB)IrpContext->DeviceObject->DeviceExtension;
    ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
           (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

    Xcb = (PEXT2_FCBVCB)FileObject->FsContext;
    if (Xcb == NULL || Xcb->Identifier.Type != EXT2VCB) {
        return STATUS_INVALID_PARAMETER;
    }

    if (!SeSinglePrivilegeCheck(
                RtlConvertLongToLuid(SE_MANAGE_VOLUME_PRIVILEGE),
                IrpContext->Irp->RequestorMode)) {
        return STATUS_ACCESS_DENIED;
    }

    *VcbOut = Vcb;

    return STATUS_SUCCESS;
}

/* If Windows was hibernated, and this is also what it does when it's shut down
   with fast startup, another system could have used the volume since. What is in
   memory is wrong in this case, also which blocks are free. The other system has
   changed these fields when it mounted the volume. */
static NTSTATUS
Ext2CheckSuperBlock(IN PEXT2_VCB Vcb)
{
    PEXT2_SUPER_BLOCK   Super;
    PUCHAR              Buffer;
    NTSTATUS            Status;

    if (IsFlagOn(SUPER_BLOCK->s_state, EXT4_ERROR_FS)) {
        return STATUS_DISK_CORRUPT_ERROR;
    }

    Buffer = Ext2AllocatePool(NonPagedPool, PAGE_SIZE, EXT2_MOVE_MAGIC);
    if (Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = Ext2ReadSync(Vcb, 0, PAGE_SIZE, Buffer, FALSE);
    if (NT_SUCCESS(Status)) {
        Super = (PEXT2_SUPER_BLOCK)(Buffer + SUPER_BLOCK_OFFSET);
        if (Super->s_magic != SUPER_BLOCK->s_magic ||
            Super->s_mnt_count != SUPER_BLOCK->s_mnt_count ||
            (Super->s_mtime != SUPER_BLOCK->s_mtime &&
             Super->s_mtime != Vcb->PreviousMountTime) ||
            !RtlEqualMemory(Super->s_uuid, SUPER_BLOCK->s_uuid,
                            sizeof(Super->s_uuid))) {
            Status = STATUS_WRONG_VOLUME;
        }
    }

    Ext2FreePool(Buffer, EXT2_MOVE_MAGIC);

    return Status;
}

/* Vcb->MainResource must be held */
static NTSTATUS
Ext2CheckVolumeState(IN PEXT2_VCB Vcb)
{
    if (IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED)) {
        return STATUS_NO_SUCH_DEVICE;
    }
    if (!IsMounted(Vcb) || IsFlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING)) {
        return STATUS_VOLUME_DISMOUNTED;
    }
    if (IsFlagOn(Vcb->Flags, VCB_VOLUME_LOCKED)) {
        return STATUS_ACCESS_DENIED;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
Ext2GetVolumeBitmap(IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIRP                        Irp = IrpContext->Irp;
    PEXTENDED_IO_STACK_LOCATION IrpSp;
    PEXT2_VCB                   Vcb = NULL;
    PSTARTING_LCN_INPUT_BUFFER  Input;
    PVOLUME_BITMAP_BUFFER       Output;
    ULONG                       InputSize, OutputSize;
    ULONG                       Header = FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer);
    ULONGLONG                   Start = 0, Total, First, End;
    ULONG                       Group, Length, Index, Count, From, To, Bytes;
    PULONG                      Bits = NULL, Copy = NULL;
    RTL_BITMAP                  Bitmap, Result;
    BOOLEAN                     VcbAcquired = FALSE;
    NTSTATUS                    Status;

    PAGED_CODE();

    __try {

        Status = Ext2CheckVolumeRequest(IrpContext, &Vcb);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        IrpSp = (PEXTENDED_IO_STACK_LOCATION)IoGetCurrentIrpStackLocation(Irp);
        InputSize = IrpSp->Parameters.FileSystemControl.InputBufferLength;
        OutputSize = IrpSp->Parameters.FileSystemControl.OutputBufferLength;
        Input = (PSTARTING_LCN_INPUT_BUFFER)
                IrpSp->Parameters.FileSystemControl.Type3InputBuffer;
        Output = (PVOLUME_BITMAP_BUFFER)Irp->UserBuffer;

        if (InputSize < sizeof(STARTING_LCN_INPUT_BUFFER) ||
            OutputSize < sizeof(VOLUME_BITMAP_BUFFER)) {
            Status = STATUS_BUFFER_TOO_SMALL;
            __leave;
        }

        __try {
            if (Irp->RequestorMode != KernelMode) {
                ProbeForRead(Input, InputSize, sizeof(UCHAR));
                ProbeForWrite(Output, OutputSize, sizeof(UCHAR));
            }
            Start = (ULONGLONG)Input->StartingLcn.QuadPart;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Status = STATUS_INVALID_USER_BUFFER;
        }
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        /* the blocks that were freed can be used after a commit */
        if (IsVcbJournaling(Vcb) && Vcb->Journal.FreedBlocks) {
            Ext2JournalSync(Vcb, FALSE);
        }

        ExAcquireResourceSharedLite(&Vcb->MainResource, TRUE);
        VcbAcquired = TRUE;

        Status = Ext2CheckVolumeState(Vcb);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        Total = TOTAL_BLOCKS;
        if (Ext2StudyMode() & 128) {    /* study: what follows is free */
            Total = max(Total, (ULONGLONG)Vcb->PartitionInformation.PartitionLength.QuadPart / BLOCK_SIZE);
        }
        if (Start >= Total) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }
        if (Total > 0xFFFFFFFF) {
            Status = STATUS_NOT_SUPPORTED;
            __leave;
        }

        /* the first bit is always the first one of a byte */
        Start &= ~7ULL;
        Bytes = (ULONG)min((Total - Start + 7) / 8, OutputSize - Header);
        End = min(Total, Start + (ULONGLONG)Bytes * 8);

        Bits = Ext2AllocatePool(PagedPool, (Bytes + 3) & ~3UL, EXT2_MOVE_MAGIC);
        Copy = Ext2AllocatePool(PagedPool, BLOCK_SIZE, EXT2_MOVE_MAGIC);
        if (Bits == NULL || Copy == NULL) {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            __leave;
        }

        /* what is not in a group, as the boot block, can't be allocated */
        RtlFillMemory(Bits, (Bytes + 3) & ~3UL, 0xFF);
        RtlInitializeBitMap(&Result, Bits, (ULONG)(End - Start));

        Group = 0;
        if (Start > EXT2_FIRST_DATA_BLOCK) {
            Group = (ULONG)((Start - EXT2_FIRST_DATA_BLOCK) / BLOCKS_PER_GROUP);
        }

        for (; Group < Vcb->sbi.s_groups_count; Group++) {

            First = (ULONGLONG)Group * BLOCKS_PER_GROUP + EXT2_FIRST_DATA_BLOCK;
            if (First >= End) {
                break;
            }

            Status = Ext2QueryBlockBitmap(Vcb, Group, Copy, &Length);
            if (!NT_SUCCESS(Status)) {
                __leave;
            }
            RtlInitializeBitMap(&Bitmap, Copy, Length);

            /* only the part of the group that was asked */
            From = (Start > First) ? (ULONG)(Start - First) : 0;
            To = (ULONG)min(Length, End - First);

            while (From < To) {
                Count = RtlFindNextForwardRunClear(&Bitmap, From, &Index);
                if (Count == 0 || Index >= To) {
                    break;
                }
                Count = min(Count, To - Index);
                RtlClearBits(&Result, (ULONG)(First + Index - Start), Count);
                From = Index + Count;
            }
        }

        if (End > TOTAL_BLOCKS) {
            From = (ULONG)(max(Start, TOTAL_BLOCKS) - Start);
            RtlClearBits(&Result, From, (ULONG)(End - Start) - From);
        }

        __try {
            Output->StartingLcn.QuadPart = (LONGLONG)Start;
            Output->BitmapSize.QuadPart = (LONGLONG)(Total - Start);
            RtlCopyMemory(Output->Buffer, Bits, Bytes);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Status = STATUS_INVALID_USER_BUFFER;
        }

        if (NT_SUCCESS(Status)) {
            Irp->IoStatus.Information = Header + Bytes;
            if (End < Total) {
                Status = STATUS_BUFFER_OVERFLOW;
            }
        }

    } __finally {

        if (VcbAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }
        if (Bits) {
            Ext2FreePool(Bits, EXT2_MOVE_MAGIC);
        }
        if (Copy) {
            Ext2FreePool(Copy, EXT2_MOVE_MAGIC);
        }

        if (!AbnormalTermination()) {
            Ext2CompleteIrpContext(IrpContext, Status);
        }
    }

    return Status;
}

/* Without a journal, wait until all the metadata is on the disk */
static NTSTATUS
Ext2MoveFlush(IN PEXT2_VCB Vcb)
{
    NTSTATUS    Status = STATUS_SUCCESS;
    ULONG       Tries;

    if (IsVcbJournaling(Vcb)) {
        return STATUS_SUCCESS;
    }

    /* Ext2FlushVcb skips the blocks that another thread is using */
    for (Tries = 1; Tries <= 20; Tries++) {
        Status = Ext2FlushVcb(Vcb);
        if (NT_SUCCESS(Status) && !Vcb->MetadataDirty) {
            return Ext2FlushDisk(Vcb);
        }
        Ext2Sleep(Tries * 10);
    }

    return NT_SUCCESS(Status) ? STATUS_DEVICE_BUSY : Status;
}

/* Add blocks at the end of the list of the old blocks. There is always enough
   place for one run per block. */
static VOID
Ext2MoveAddRun(
    IN PEXT2_MOVE   Move,
    IN ULONG        Block,
    IN ULONG        Number
)
{
    PEXT2_MOVE_RUN  Last;

    if (Move->RunCount) {
        Last = &Move->Runs[Move->RunCount - 1];
        if (Last->Block + Last->Number == Block) {
            Last->Number += Number;
            return;
        }
    }

    Move->Runs[Move->RunCount].Block = Block;
    Move->Runs[Move->RunCount].Number = Number;
    Move->RunCount++;
}

/* Copy the data of the old blocks to the new ones */
static NTSTATUS
Ext2MoveCopy(IN PEXT2_MOVE Move)
{
    PEXT2_VCB   Vcb = Move->Vcb;
    ULONGLONG   Target = (ULONGLONG)Move->Lcn << BLOCK_BITS;
    ULONGLONG   Source;
    ULONG       i, Filled = 0, Left, Size;
    NTSTATUS    Status;

    for (i = 0; i < Move->RunCount; i++) {

        Source = (ULONGLONG)Move->Runs[i].Block << BLOCK_BITS;
        Left = Move->Runs[i].Number << BLOCK_BITS;

        while (Left > 0) {

            Size = min(Left, Move->BufferSize - Filled);
            Status = Ext2ReadSync(Vcb, Source, Size, Move->Buffer + Filled,
                                  FALSE);
            if (!NT_SUCCESS(Status)) {
                return Status;
            }
            Source += Size;
            Left -= Size;
            Filled += Size;

            if (Filled == Move->BufferSize ||
                (Left == 0 && i + 1 == Move->RunCount)) {
                Status = Ext2WriteSync(Vcb, Target, Filled, Move->Buffer);
                if (!NT_SUCCESS(Status)) {
                    return Status;
                }
                Target += Filled;
                Filled = 0;
            }
        }
    }

    return STATUS_SUCCESS;
}

/* The file uses the new blocks now */
static VOID
Ext2MoveFreeOld(IN PEXT2_MOVE Move)
{
    PEXT2_VCB   Vcb = Move->Vcb;
    PEXT2_MCB   Mcb = Move->Mcb;
    ULONG       i;

    for (i = 0; i < Move->RunCount; i++) {
        Ext2FreeBlock(Move->IrpContext, Vcb, Move->Runs[i].Block,
                      Move->Runs[i].Number);
    }

    if (IsZoneInited(Mcb) &&
        (!Ext2RemoveBlockExtent(Vcb, Mcb, Move->Vcn, Move->Number) ||
         !Ext2AddBlockExtent(Vcb, Mcb, Move->Vcn, Move->Lcn, Move->Number))) {
        ClearLongFlag(Mcb->Flags, MCB_ZONE_INITED);
        Ext2ClearAllExtents(&Mcb->Extents);
    }
}

/* One step for a file with extents */
static NTSTATUS
Ext2MoveExtents(IN PEXT2_MOVE Move)
{
    PEXT2_VCB               Vcb = Move->Vcb;
    struct inode           *Inode = &Move->Mcb->Inode;
    struct ext4_ext_list    Old = {0}, New = {0};
    struct ext4_extent     *Ex, Part;
    __u32                   Root[15], OldRoot[15];
    __u64                   OldBlocks = Inode->i_blocks;
    ULONGLONG               Start, End, From, To, Block;
    ULONGLONG               First = Move->Vcn;
    ULONGLONG               Last = First + Move->Number;
    ULONG                   i, Found = 0;
    BOOLEAN                 bReserved = FALSE, bStored = FALSE, bDone = FALSE;
    BOOLEAN                 bAdded = FALSE;
    NTSTATUS                Status = STATUS_SUCCESS;
    int                     rc;

    C_ASSERT(sizeof(Root) == sizeof(((struct inode *)0)->i_block));

    rc = ext4_ext_list_load(Inode, &Old);
    if (rc) {
        return Ext2WinntError(rc);
    }

    /* prepare the list of the new extents */
    for (i = 0; i < Old.count && !rc; i++) {

        Ex = &Old.extents[i];
        Start = le32_to_cpu(Ex->ee_block);
        End = Start + ext4_ext_get_actual_len(Ex);
        Block = ext4_ext_pblock(Ex);

        if (End <= First || Start >= Last) {
            rc = ext4_ext_list_add(&New, Ex);
            continue;
        }

        From = max(Start, First);
        To = min(End, Last);
        if (ext4_ext_is_unwritten(Ex) || Block + (End - Start) > TOTAL_BLOCKS) {
            Status = STATUS_INVALID_PARAMETER;
            goto errorout;
        }
        Ext2MoveAddRun(Move, (ULONG)(Block + From - Start), (ULONG)(To - From));
        Found += (ULONG)(To - From);

        if (Start < From) {
            Part = *Ex;
            Part.ee_len = cpu_to_le16((USHORT)(From - Start));
            rc = ext4_ext_list_add(&New, &Part);
        }
        if (!rc && !bAdded) {
            RtlZeroMemory(&Part, sizeof(Part));
            Part.ee_block = cpu_to_le32(Move->Vcn);
            Part.ee_len = cpu_to_le16((USHORT)Move->Number);
            ext4_ext_store_pblock(&Part, Move->Lcn);
            rc = ext4_ext_list_add(&New, &Part);
            bAdded = TRUE;
        }
        if (!rc && To < End) {
            Part = *Ex;
            Part.ee_block = cpu_to_le32((ULONG)To);
            Part.ee_len = cpu_to_le16((USHORT)(End - To));
            ext4_ext_store_pblock(&Part, Block + To - Start);
            rc = ext4_ext_list_add(&New, &Part);
        }
    }
    if (rc) {
        Status = Ext2WinntError(rc);
        goto errorout;
    }

    /* there must not be any hole */
    if (Found != Move->Number) {
        Status = STATUS_INVALID_PARAMETER;
        goto errorout;
    }

    Status = Ext2ReserveBlocks(Move->IrpContext, Vcb, Move->Lcn, Move->Number);
    if (!NT_SUCCESS(Status)) {
        goto errorout;
    }
    bReserved = TRUE;

    Status = Ext2MoveCopy(Move);
    if (!NT_SUCCESS(Status)) {
        goto errorout;
    }

    rc = ext4_ext_list_store(Move->IrpContext, Inode, &New, Move->Hint, Root);
    if (rc) {
        Status = Ext2WinntError(rc);
        goto errorout;
    }
    bStored = TRUE;

    Status = Ext2MoveFlush(Vcb);
    if (!NT_SUCCESS(Status)) {
        goto errorout;
    }

    RtlCopyMemory(OldRoot, Inode->i_block, sizeof(OldRoot));
    RtlCopyMemory(Inode->i_block, Root, sizeof(Root));
    Inode->i_blocks += New.num_blocks * (ULONGLONG)(BLOCK_SIZE >> 9);
    Inode->i_blocks -= Old.num_blocks * (ULONGLONG)(BLOCK_SIZE >> 9);

    if (!Ext2SaveInode(Move->IrpContext, Vcb, Inode)) {
        RtlCopyMemory(Inode->i_block, OldRoot, sizeof(OldRoot));
        Inode->i_blocks = OldBlocks;
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto errorout;
    }
    bDone = TRUE;

    Status = Ext2MoveFlush(Vcb);
    if (NT_SUCCESS(Status)) {
        for (i = 0; i < Old.num_blocks; i++) {
            Ext2FreeBlock(Move->IrpContext, Vcb, Old.blocks[i], 1);
        }
    } else {
        /* the disk could still refer to the old blocks, so don't free them */
        Move->RunCount = 0;
    }
    Ext2MoveFreeOld(Move);

errorout:

    if (!bDone) {
        if (bStored) {
            for (i = 0; i < New.num_blocks; i++) {
                Ext2FreeBlock(Move->IrpContext, Vcb, New.blocks[i], 1);
            }
        }
        if (bReserved) {
            Ext2FreeBlock(Move->IrpContext, Vcb, Move->Lcn, Move->Number);
        }
    }

    ext4_ext_list_free(&Old);
    ext4_ext_list_free(&New);

    return Status;
}

/* Find where the number of a block of a file is stored: at Offset on the disk,
   or in the inode if Offset is 0. Slot is the index in the inode, and Number is
   how many following blocks are stored in the same place. */
static NTSTATUS
Ext2MoveFindPointer(
    IN PEXT2_MOVE   Move,
    IN ULONG        Index,
    OUT PULONGLONG  Offset,
    OUT PULONG      Slot,
    OUT PULONG      Number
)
{
    PEXT2_VCB   Vcb = Move->Vcb;
    ULONG       Layer, Unit, Block;

    if (Index < EXT2_NDIR_BLOCKS) {
        *Offset = 0;
        *Slot = Index;
        *Number = EXT2_NDIR_BLOCKS - Index;
        return STATUS_SUCCESS;
    }
    Index -= EXT2_NDIR_BLOCKS;

    for (Layer = 1; Layer < EXT2_BLOCK_TYPES; Layer++) {
        if (Index < Vcb->max_blocks_per_layer[Layer]) {
            break;
        }
        Index -= Vcb->max_blocks_per_layer[Layer];
    }
    if (Layer == EXT2_BLOCK_TYPES) {
        return STATUS_INVALID_PARAMETER;
    }

    Block = Move->Mcb->Inode.i_block[EXT2_NDIR_BLOCKS - 1 + Layer];

    for (;;) {

        if (Block == 0) {
            return STATUS_INVALID_PARAMETER;
        }
        if (Block >= TOTAL_BLOCKS) {
            return STATUS_DISK_CORRUPT_ERROR;
        }

        Unit = (Layer > 1) ? Vcb->max_blocks_per_layer[Layer - 1] : 1;
        *Offset = ((ULONGLONG)Block << BLOCK_BITS) +
                  (Index / Unit) * sizeof(ULONG);
        if (Layer == 1) {
            *Number = BLOCK_SIZE / sizeof(ULONG) - Index;
            return STATUS_SUCCESS;
        }

        if (!Ext2LoadBuffer(Move->IrpContext, Vcb, *Offset,
                            sizeof(ULONG), &Block)) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        Index %= Unit;
        Layer--;
    }
}

/* Read or write the numbers of the blocks of this step */
static NTSTATUS
Ext2MovePointers(
    IN PEXT2_MOVE   Move,
    IN BOOLEAN      bWrite,
    IN OUT PULONG   Blocks
)
{
    PEXT2_VCB       Vcb = Move->Vcb;
    struct inode   *Inode = &Move->Mcb->Inode;
    ULONGLONG       Offset;
    ULONG           Done, Number, Slot = 0;
    NTSTATUS        Status;

    for (Done = 0; Done < Move->Number; Done += Number) {

        Status = Ext2MoveFindPointer(Move, Move->Vcn + Done, &Offset, &Slot,
                                     &Number);
        if (!NT_SUCCESS(Status)) {
            return Status;
        }
        Number = min(Number, Move->Number - Done);

        if (Offset == 0) {
            if (bWrite) {
                RtlCopyMemory(&Inode->i_block[Slot], Blocks + Done,
                              Number * sizeof(ULONG));
                if (!Ext2SaveInode(Move->IrpContext, Vcb, Inode)) {
                    return STATUS_INSUFFICIENT_RESOURCES;
                }
            } else {
                RtlCopyMemory(Blocks + Done, &Inode->i_block[Slot],
                              Number * sizeof(ULONG));
            }
        } else if (bWrite) {
            if (!Ext2SaveBuffer(Move->IrpContext, Vcb, Offset,
                                Number * sizeof(ULONG), Blocks + Done)) {
                return STATUS_INSUFFICIENT_RESOURCES;
            }
        } else {
            if (!Ext2LoadBuffer(Move->IrpContext, Vcb, Offset,
                                Number * sizeof(ULONG), Blocks + Done)) {
                return STATUS_INSUFFICIENT_RESOURCES;
            }
        }
    }

    return STATUS_SUCCESS;
}

/* One step for a file with indirect blocks. These stay where they are. */
static NTSTATUS
Ext2MoveIndirect(IN PEXT2_MOVE Move)
{
    PEXT2_VCB   Vcb = Move->Vcb;
    PULONG      Old, New;
    ULONG       i;
    NTSTATUS    Status;

    Old = Ext2AllocatePool(PagedPool, Move->Number * 2 * sizeof(ULONG),
                           EXT2_MOVE_MAGIC);
    if (Old == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    New = Old + Move->Number;

    Status = Ext2MovePointers(Move, FALSE, Old);
    if (!NT_SUCCESS(Status)) {
        goto errorout;
    }

    for (i = 0; i < Move->Number; i++) {
        if (Old[i] < EXT2_FIRST_DATA_BLOCK || Old[i] == 0 ||
            Old[i] >= TOTAL_BLOCKS) {
            Status = Old[i] ? STATUS_DISK_CORRUPT_ERROR :
                              STATUS_INVALID_PARAMETER;
            goto errorout;
        }
        Ext2MoveAddRun(Move, Old[i], 1);
        New[i] = Move->Lcn + i;
    }

    Status = Ext2ReserveBlocks(Move->IrpContext, Vcb, Move->Lcn, Move->Number);
    if (!NT_SUCCESS(Status)) {
        goto errorout;
    }

    Status = Ext2MoveCopy(Move);
    if (NT_SUCCESS(Status)) {
        Status = Ext2MoveFlush(Vcb);
    }
    if (!NT_SUCCESS(Status)) {
        Ext2FreeBlock(Move->IrpContext, Vcb, Move->Lcn, Move->Number);
        goto errorout;
    }

    Status = Ext2MovePointers(Move, TRUE, New);
    if (!NT_SUCCESS(Status)) {
        /* if this fails too, both the old and the new blocks are in use */
        if (NT_SUCCESS(Ext2MovePointers(Move, TRUE, Old)) &&
            NT_SUCCESS(Ext2MoveFlush(Vcb))) {
            Ext2FreeBlock(Move->IrpContext, Vcb, Move->Lcn, Move->Number);
        }
        ClearLongFlag(Move->Mcb->Flags, MCB_ZONE_INITED);
        Ext2ClearAllExtents(&Move->Mcb->Extents);
        goto errorout;
    }

    Status = Ext2MoveFlush(Vcb);
    if (!NT_SUCCESS(Status)) {
        /* the disk could still refer to the old blocks, so don't free them */
        Move->RunCount = 0;
    }
    Ext2MoveFreeOld(Move);

errorout:

    Ext2FreePool(Old, EXT2_MOVE_MAGIC);

    return Status;
}

/* The files FVE2.{id} keep the place of the metadata of BitLocker, which is
   always at the same place of the volume. Only BitLocker itself, in the kernel,
   can place them. */
static BOOLEAN
Ext2MoveIsBitLocker(IN PEXT2_MCB Mcb)
{
    UNICODE_STRING  Folder = RTL_CONSTANT_STRING(L"System Volume Information");
    UNICODE_STRING  Prefix = RTL_CONSTANT_STRING(L"FVE2.");

    return Mcb->Parent && Mcb->Parent->Parent &&
           IsMcbRoot(Mcb->Parent->Parent) &&
           RtlEqualUnicodeString(&Mcb->Parent->ShortName, &Folder, TRUE) &&
           RtlPrefixUnicodeString(&Prefix, &Mcb->ShortName, TRUE);
}

/* Can this file be moved ? Its locks must be held. */
static NTSTATUS
Ext2MoveCheckFile(
    IN PEXT2_VCB    Vcb,
    IN PEXT2_FCB    Fcb,
    IN ULONGLONG    End,
    IN KPROCESSOR_MODE Mode
)
{
    struct inode   *Inode = &Fcb->Mcb->Inode;

    if (IsFileDeleted(Fcb->Mcb)) {
        return STATUS_FILE_DELETED;
    }

    if (!S_ISREG(Inode->i_mode) || IsDirectory(Fcb) || IsSpecialFile(Fcb) ||
        IsSymLink(Fcb) || IsFlagOn(Fcb->Flags, FCB_PAGE_FILE)) {
        return STATUS_NOT_SUPPORTED;
    }

    /* The other names of this file have their own copy of the inode in memory,
       which would still refer to the old blocks. And the boot loaders make
       their files immutable since they need them to stay in the same place. */
    if (Inode->i_nlink != 1 || IsFlagOn(Inode->i_flags, EXT4_IMMUTABLE_FL)) {
        return STATUS_NOT_SUPPORTED;
    }
    if (Mode != KernelMode && Ext2MoveIsBitLocker(Fcb->Mcb)) {
        return STATUS_NOT_SUPPORTED;
    }

    if (End > (Inode->i_size + BLOCK_SIZE - 1) >> BLOCK_BITS) {
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

/* Lock everything, do one step, and unlock */
static NTSTATUS
Ext2MoveStep(
    IN PEXT2_MOVE   Move,
    IN PEXT2_FCB    Fcb
)
{
    PEXT2_VCB   Vcb = Move->Vcb;
    BOOLEAN     JournalAcquired = FALSE;
    BOOLEAN     VcbAcquired = FALSE;
    BOOLEAN     FcbAcquired = FALSE;
    BOOLEAN     PagingAcquired = FALSE;
    NTSTATUS    Status;

    Move->RunCount = 0;

    __try {

        /* also needed without a journal, if freed blocks are trimmed */
        if (IsVcbUsingJournalLock(Vcb)) {
            Ext2JournalBegin(Vcb, (ULONGLONG)Move->Number << BLOCK_BITS,
                             !Move->IrpContext->IsTopLevel);
            JournalAcquired = TRUE;
        }
        if (IsVcbJournaling(Vcb)) {
            ExAcquireResourceSharedLite(&Vcb->MainResource, TRUE);
        } else {
            /* needed by Ext2FlushVcb */
            ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
        }
        VcbAcquired = TRUE;

        Status = Ext2CheckVolumeState(Vcb);
        if (NT_SUCCESS(Status) && IsVcbReadOnly(Vcb)) {
            Status = STATUS_MEDIA_WRITE_PROTECTED;
        }
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        /* the last one waits for the i/o in progress */
        ExAcquireResourceExclusiveLite(&Fcb->MainResource, TRUE);
        FcbAcquired = TRUE;
        ExAcquireResourceExclusiveLite(&Fcb->PagingIoResource, TRUE);
        PagingAcquired = TRUE;

        Status = Ext2MoveCheckFile(Vcb, Fcb,
                                   (ULONGLONG)Move->Vcn + Move->Number,
                                   Move->IrpContext->Irp->RequestorMode);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        if (INODE_HAS_EXTENT(&Move->Mcb->Inode)) {
            Status = Ext2MoveExtents(Move);
        } else {
            Status = Ext2MoveIndirect(Move);
        }

        /* don't leave this to two concurrent reads */
        if (!IsZoneInited(Move->Mcb)) {
            Ext2InitializeZone(Move->IrpContext, Vcb, Move->Mcb);
        }

    } __finally {

        if (PagingAcquired) {
            ExReleaseResourceLite(&Fcb->PagingIoResource);
        }
        if (FcbAcquired) {
            ExReleaseResourceLite(&Fcb->MainResource);
        }
        if (VcbAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }
        if (JournalAcquired) {
            Ext2JournalEnd(Vcb);
        }
    }

    return Status;
}

NTSTATUS
Ext2MoveFile(IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIRP                        Irp = IrpContext->Irp;
    PEXTENDED_IO_STACK_LOCATION IrpSp;
    PEXT2_VCB                   Vcb = NULL;
    PEXT2_FCB                   Fcb;
    PFILE_OBJECT                File = NULL;
    HANDLE                      Handle;
    EXT2_MOVE                   Move = {0};
    LONGLONG                    Vcn, Lcn, Left;
    ULONG                       InputSize, Step;
    NTSTATUS                    Status;

    PAGED_CODE();

    __try {

        /* the handle is only valid in this process, so never queue this */
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

        Status = Ext2CheckVolumeRequest(IrpContext, &Vcb);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        IrpSp = (PEXTENDED_IO_STACK_LOCATION)IoGetCurrentIrpStackLocation(Irp);
        InputSize = IrpSp->Parameters.FileSystemControl.InputBufferLength;

#ifdef _WIN64
        if (IoIs32bitProcess(Irp)) {

            PMOVE_FILE_DATA32 Data32 = Irp->AssociatedIrp.SystemBuffer;

            if (Data32 == NULL || InputSize < sizeof(MOVE_FILE_DATA32)) {
                Status = STATUS_BUFFER_TOO_SMALL;
                __leave;
            }
            Handle = (HANDLE)(LONG_PTR)(LONG)Data32->FileHandle;
            Vcn = Data32->StartingVcn.QuadPart;
            Lcn = Data32->StartingLcn.QuadPart;
            Left = Data32->ClusterCount;

        } else
#endif
        {
            PMOVE_FILE_DATA Data = Irp->AssociatedIrp.SystemBuffer;

            if (Data == NULL || InputSize < sizeof(MOVE_FILE_DATA)) {
                Status = STATUS_BUFFER_TOO_SMALL;
                __leave;
            }
            Handle = Data->FileHandle;
            Vcn = Data->StartingVcn.QuadPart;
            Lcn = Data->StartingLcn.QuadPart;
            Left = Data->ClusterCount;
        }

        if (IsVcbReadOnly(Vcb)) {
            Status = STATUS_MEDIA_WRITE_PROTECTED;
            __leave;
        }

        Status = Ext2CheckSuperBlock(Vcb);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        /* also ensures that the block numbers have 32 bits */
        if (TOTAL_BLOCKS > 0xFFFFFFFF || Left == 0 ||
            Vcn < 0 || Vcn > (LONGLONG)0xFFFFFFFF - Left ||
            Lcn < (LONGLONG)EXT2_FIRST_DATA_BLOCK ||
            Lcn > (LONGLONG)TOTAL_BLOCKS - Left) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        Status = ObReferenceObjectByHandle(Handle, 0, *IoFileObjectType,
                                           Irp->RequestorMode, (PVOID *)&File,
                                           NULL);
        if (!NT_SUCCESS(Status)) {
            File = NULL;
            __leave;
        }

        /* is it a file of this volume ? */
        if (File->Vpb == NULL || File->Vpb->DeviceObject != Vcb->DeviceObject ||
            IsFlagOn(File->Flags, FO_CLEANUP_COMPLETE)) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }
        Fcb = (PEXT2_FCB)File->FsContext;
        if (Fcb == NULL || Fcb->Identifier.Type != EXT2FCB ||
            Fcb->Identifier.Size != sizeof(EXT2_FCB) || Fcb->Vcb != Vcb) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        Move.IrpContext = IrpContext;
        Move.Vcb = Vcb;
        Move.Mcb = Fcb->Mcb;

        /* the next requests are likely to use the blocks before these ones */
        Move.Hint = (ULONG)(Lcn + Left);

        Move.Runs = Ext2AllocatePool(PagedPool, (EXT2_MOVE_STEP >> BLOCK_BITS) *
                                     sizeof(EXT2_MOVE_RUN), EXT2_MOVE_MAGIC);
        for (Move.BufferSize = EXT2_MOVE_BUFFER;
             Move.BufferSize >= EXT2_MOVE_MIN_BUFFER; Move.BufferSize /= 2) {
            Move.Buffer = Ext2AllocatePool(NonPagedPool, Move.BufferSize,
                                           EXT2_MOVE_MAGIC);
            if (Move.Buffer) {
                break;
            }
        }
        if (Move.Runs == NULL || Move.Buffer == NULL) {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            __leave;
        }

        while (Left > 0) {

            if (Irp->Cancel) {
                Status = STATUS_CANCELLED;
                break;
            }

            /* stay in one group of blocks */
            Step = BLOCKS_PER_GROUP -
                   (ULONG)(Lcn - EXT2_FIRST_DATA_BLOCK) % BLOCKS_PER_GROUP;
            Step = min(Step, EXT2_MOVE_STEP >> BLOCK_BITS);
            Step = (ULONG)min((LONGLONG)Step, Left);

            Move.Vcn = (ULONG)Vcn;
            Move.Lcn = (ULONG)Lcn;
            Move.Number = Step;

            Status = Ext2MoveStep(&Move, Fcb);
            if (!NT_SUCCESS(Status)) {
                break;
            }

            Vcn += Step;
            Lcn += Step;
            Left -= Step;
        }

    } __finally {

        if (Move.Buffer) {
            Ext2FreePool(Move.Buffer, EXT2_MOVE_MAGIC);
        }
        if (Move.Runs) {
            Ext2FreePool(Move.Runs, EXT2_MOVE_MAGIC);
        }
        if (File) {
            ObDereferenceObject(File);
        }

        if (!AbnormalTermination()) {
            Irp->IoStatus.Information = 0;
            Ext2CompleteIrpContext(IrpContext, Status);
        }
    }

    return Status;
}
