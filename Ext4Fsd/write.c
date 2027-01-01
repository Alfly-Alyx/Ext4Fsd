/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             write.c
 * PROGRAMMER:       Matt Wu <mattwu@163.com>
 * HOMEPAGE:         http://www.ext2fsd.com
 * UPDATE HISTORY:
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

#define DL_FLP  DL_DBG

/* DEFINITIONS *************************************************************/

#define EXT2_FLPFLUSH_MAGIC 'FF2E'

/* how much is zeroed at once */
#define EXT2_ZERO_SIZE      0x10000

typedef struct _EXT2_FLPFLUSH_CONTEXT {

    PEXT2_VCB           Vcb;
    PEXT2_FCB           Fcb;
    PFILE_OBJECT        FileObject;

    KDPC                Dpc;
    KTIMER              Timer;
    WORK_QUEUE_ITEM     Item;

} EXT2_FLPFLUSH_CONTEXT, *PEXT2_FLPFLUSH_CONTEXT;

VOID
Ext2FloppyFlush(IN PVOID Parameter);

VOID
Ext2FloppyFlushDpc (
    IN PKDPC Dpc,
    IN PVOID DeferredContext,
    IN PVOID SystemArgument1,
    IN PVOID SystemArgument2);

NTSTATUS
Ext2WriteComplete (IN PEXT2_IRP_CONTEXT IrpContext);

NTSTATUS
Ext2WriteFile (IN PEXT2_IRP_CONTEXT IrpContext);

NTSTATUS
Ext2WriteVolume (IN PEXT2_IRP_CONTEXT IrpContext);

VOID
Ext2DeferWrite(IN PEXT2_IRP_CONTEXT, PIRP Irp);

/* FUNCTIONS *************************************************************/

VOID
Ext2FloppyFlush(IN PVOID Parameter)
{
    PEXT2_FLPFLUSH_CONTEXT Context;
    PFILE_OBJECT           FileObject;
    PEXT2_FCB Fcb;
    PEXT2_VCB Vcb;

    Context = (PEXT2_FLPFLUSH_CONTEXT) Parameter;
    FileObject = Context->FileObject;
    Fcb = Context->Fcb;
    Vcb = Context->Vcb;

    DEBUG(DL_FLP, ("Ext2FloppyFlushing ...\n"));

    IoSetTopLevelIrp((PIRP)FSRTL_FSP_TOP_LEVEL_IRP);

    if (FileObject) {
        ASSERT(Fcb == (PEXT2_FCB)FileObject->FsContext);
        ExAcquireResourceExclusiveLite(&Fcb->MainResource, TRUE);
        ExAcquireSharedStarveExclusive(&Fcb->PagingIoResource, TRUE);
        ExReleaseResourceLite(&Fcb->PagingIoResource);

        CcFlushCache(&(Fcb->SectionObject), NULL, 0, NULL);
        ExReleaseResourceLite(&Fcb->MainResource);

        ObDereferenceObject(FileObject);
    }

    if (Vcb) {
        ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);

        ExAcquireSharedStarveExclusive(&Vcb->PagingIoResource, TRUE);
        ExReleaseResourceLite(&Vcb->PagingIoResource);

        Ext2FlushVolume(NULL, Vcb, FALSE);
        ExReleaseResourceLite(&Vcb->MainResource);
        Ext2JournalSync(Vcb, FALSE);
    }

    IoSetTopLevelIrp(NULL);
    Ext2FreePool(Parameter, EXT2_FLPFLUSH_MAGIC);
}

VOID
Ext2FloppyFlushDpc (
    IN PKDPC Dpc,
    IN PVOID DeferredContext,
    IN PVOID SystemArgument1,
    IN PVOID SystemArgument2
)
{
    PEXT2_FLPFLUSH_CONTEXT Context;

    Context = (PEXT2_FLPFLUSH_CONTEXT) DeferredContext;

    DEBUG(DL_FLP, ("Ext2FloppyFlushDpc is to be started...\n"));

    ExQueueWorkItem(&Context->Item, CriticalWorkQueue);
}

VOID
Ext2StartFloppyFlushDpc (
    PEXT2_VCB   Vcb,
    PEXT2_FCB   Fcb,
    PFILE_OBJECT FileObject )
{
    LARGE_INTEGER          OneSecond;
    PEXT2_FLPFLUSH_CONTEXT Context;

    /* no Vcb: only the file has to be flushed */
    ASSERT(Vcb == NULL || IsFlagOn(Vcb->Flags, VCB_FLOPPY_DISK));

    Context = Ext2AllocatePool(
                  NonPagedPool,
                  sizeof(EXT2_FLPFLUSH_CONTEXT),
                  EXT2_FLPFLUSH_MAGIC
              );

    if (!Context) {
        DEBUG(DL_ERR, ( "Ex2StartFloppy...: failed to allocate Context\n"));
        DbgBreak();
        return;
    }

    KeInitializeTimer(&Context->Timer);

    KeInitializeDpc( &Context->Dpc,
                     Ext2FloppyFlushDpc,
                     Context );

    ExInitializeWorkItem( &Context->Item,
                          Ext2FloppyFlush,
                          Context );

    Context->Vcb = Vcb;
    Context->Fcb = Fcb;
    Context->FileObject = FileObject;

    if (FileObject) {
        ObReferenceObject(FileObject);
    }

    OneSecond.QuadPart = (LONGLONG)-1*1000*1000*10;
    KeSetTimer( &Context->Timer,
                OneSecond,
                &Context->Dpc );
}

static NTSTATUS
Ext2ZeroDiskCompletion (
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP           Irp,
    IN PVOID          Context
    )
{
    *Irp->UserIosb = Irp->IoStatus;
    KeSetEvent((PKEVENT)Context, 0, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Write zeros to the disk, or read and write a sector to zero a part of it.
   This doesn't need APCs, since it's called while the memory manager writes
   pages. */
static NTSTATUS
Ext2ZeroDisk (
    IN PEXT2_VCB    Vcb,
    IN ULONG        MajorFunction,
    IN PVOID        Zeros,
    IN LONGLONG     Offset,
    IN ULONG        Length
    )
{
    LARGE_INTEGER   Lba;
    IO_STATUS_BLOCK IoStatus = {0};
    KEVENT          Event;
    PIRP            Irp;
    PMDL            Mdl;

    Lba.QuadPart = Offset;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Irp = IoBuildAsynchronousFsdRequest(MajorFunction, Vcb->TargetDeviceObject,
                                        Zeros, Length, &Lba, &IoStatus);
    if (!Irp) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    IoSetCompletionRoutine(Irp, Ext2ZeroDiskCompletion, &Event,
                           TRUE, TRUE, TRUE);
    IoCallDriver(Vcb->TargetDeviceObject, Irp);
    KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);

    while ((Mdl = Irp->MdlAddress) != NULL) {
        Irp->MdlAddress = Mdl->Next;
        MmUnlockPages(Mdl);
        IoFreeMdl(Mdl);
    }
    if (Irp->AssociatedIrp.SystemBuffer &&
        IsFlagOn(Irp->Flags, IRP_DEALLOCATE_BUFFER)) {
        ExFreePool(Irp->AssociatedIrp.SystemBuffer);
    }
    IoFreeIrp(Irp);

    return IoStatus.Status;
}

NTSTATUS
Ext2ZeroBlocks (
    IN PEXT2_VCB    Vcb,
    IN ULONGLONG    Block,
    IN ULONG        Number
    )
{
    LONGLONG        Offset = (LONGLONG)(Block << BLOCK_BITS);
    LONGLONG        End = Offset + ((LONGLONG)Number << BLOCK_BITS);
    ULONG           Size;
    PVOID           Zeros;
    NTSTATUS        Status = STATUS_SUCCESS;

    Zeros = Ext2AllocatePool(NonPagedPool, EXT2_ZERO_SIZE, EXT2_DATA_MAGIC);
    if (!Zeros) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(Zeros, EXT2_ZERO_SIZE);

    for (; Offset < End && NT_SUCCESS(Status); Offset += Size) {
        Size = (ULONG)min(End - Offset, EXT2_ZERO_SIZE);
        Status = Ext2ZeroDisk(Vcb, IRP_MJ_WRITE, Zeros, Offset, Size);
    }

    Ext2FreePool(Zeros, EXT2_DATA_MAGIC);

    return Status;
}

/* Write zeros to the blocks of a file from Start to End, but not to its holes.
   Without Partial, the end of the sector with Start is already zero. */
static NTSTATUS
Ext2ZeroDiskRange (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN LONGLONG             Start,
    IN LONGLONG             End,
    IN BOOLEAN              Partial
    )
{
    PEXT2_EXTENT    Chain, Extent;
    PVOID           Zeros;
    ULONG           Size, Done, Part;
    NTSTATUS        Status = STATUS_SUCCESS;

    /* zeros on the disk would not be zeros in the file */
    if (IsInodeEncrypted(Vcb, &Mcb->Inode)) {
        while (Start < End && NT_SUCCESS(Status)) {
            Size = (ULONG)min(End - Start, 0x4000000);
            Status = Ext2CryptWriteFile(IrpContext, Vcb, Mcb, (ULONGLONG)Start,
                                        NULL, Size);
            Start += Size;
        }
        return Status;
    }

    if (Start >= End) {
        return STATUS_SUCCESS;
    }

    Zeros = Ext2AllocatePool(NonPagedPool, EXT2_ZERO_SIZE, EXT2_DATA_MAGIC);
    if (!Zeros) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Part = (ULONG)(Start & (SECTOR_SIZE - 1));
    if (Partial && Part) {
        Status = Ext2BuildExtents(IrpContext, Vcb, Mcb,
                                  (ULONGLONG)(Start - Part), SECTOR_SIZE,
                                  FALSE, &Chain);
        if (NT_SUCCESS(Status) && Chain) {
            Status = Ext2ZeroDisk(Vcb, IRP_MJ_READ, Zeros, Chain->Lba,
                                  SECTOR_SIZE);
            if (NT_SUCCESS(Status)) {
                RtlZeroMemory((PUCHAR)Zeros + Part, SECTOR_SIZE - Part);
                Status = Ext2ZeroDisk(Vcb, IRP_MJ_WRITE, Zeros, Chain->Lba,
                                      SECTOR_SIZE);
            }
        }
        if (Chain) {
            Ext2DestroyExtentChain(Chain);
        }
    }

    Start = CEILING_ALIGNED(ULONGLONG, (ULONGLONG)Start, (ULONGLONG)SECTOR_SIZE);
    RtlZeroMemory(Zeros, EXT2_ZERO_SIZE);

    while (Start < End && NT_SUCCESS(Status)) {

        Size = (ULONG)min(End - Start, 0x4000000);
        Status = Ext2BuildExtents(IrpContext, Vcb, Mcb, (ULONGLONG)Start, Size,
                                  FALSE, &Chain);

        for (Extent = Chain; Extent && NT_SUCCESS(Status);
             Extent = Extent->Next) {
            for (Done = 0; Done < Extent->Length && NT_SUCCESS(Status);
                 Done += Part) {
                Part = min(Extent->Length - Done, EXT2_ZERO_SIZE);
                Status = Ext2ZeroDisk(Vcb, IRP_MJ_WRITE, Zeros,
                                      Extent->Lba + Done, Part);
            }
        }

        if (Chain) {
            Ext2DestroyExtentChain(Chain);
        }
        Start += Size;
    }

    Ext2FreePool(Zeros, EXT2_DATA_MAGIC);

    return Status;
}

/* A file was made shorter: zero the rest of its last block on the disk. The page
   in the cache is zeroed too, but maybe written much later. The caller owns both
   resources of the file. */
VOID
Ext2ZeroBlockEnd (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN LONGLONG             Offset
    )
{
    Ext2ZeroDiskRange(IrpContext, Vcb, Mcb, Offset,
                      CEILING_ALIGNED(ULONGLONG, (ULONGLONG)Offset,
                                      (ULONGLONG)BLOCK_SIZE), TRUE);
}

/* Zero the block with the end of the valid data after it, on the disk, before
   the file is made longer. It can have old data of a file that was made shorter
   while it was not in the cache. If a program then writes another page of a
   mapped file, all before this page becomes valid. The caller owns both
   resources of the file. */
NTSTATUS
Ext2ZeroLastBlock (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_FCB            Fcb
    )
{
    LONGLONG    Start = Fcb->Header.ValidDataLength.QuadPart;

    return Ext2ZeroDiskRange(IrpContext, Vcb, Fcb->Mcb, Start,
                             CEILING_ALIGNED(ULONGLONG, (ULONGLONG)Start,
                                             (ULONGLONG)BLOCK_SIZE), TRUE);
}

/* Zero the first and the last block of a write that covers only a part of them,
   if they were never written: the write makes the whole block valid, with the
   old data of the disk around what is written. */
static NTSTATUS
Ext2ZeroNewBlocks (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN LONGLONG             Offset,
    IN ULONG                Length
    )
{
    PEXT2_EXTENT    Chain;
    PVOID           Zeros;
    LONGLONG        End = Offset + Length;
    LONGLONG        Block[2];
    ULONG           i, Count = 0;
    NTSTATUS        Status = STATUS_SUCCESS;

    /* the encrypted writes take care of it */
    if (IsInodeEncrypted(Vcb, &Mcb->Inode)) {
        return STATUS_SUCCESS;
    }

    if (Offset & (BLOCK_SIZE - 1)) {
        Block[Count++] = Offset - (Offset & (BLOCK_SIZE - 1));
    }
    if (End & (BLOCK_SIZE - 1)) {
        Block[Count] = End - (End & (BLOCK_SIZE - 1));
        if (0 == Count || Block[0] != Block[1]) {
            Count++;
        }
    }

    for (i = 0; i < Count && NT_SUCCESS(Status); i++) {

        /* blocks that were never written are like holes here */
        Status = Ext2BuildExtents(IrpContext, Vcb, Mcb, (ULONGLONG)Block[i],
                                  BLOCK_SIZE, FALSE, &Chain);
        if (Chain) {
            Ext2DestroyExtentChain(Chain);
            continue;
        }
        if (!NT_SUCCESS(Status)) {
            break;
        }

        Zeros = Ext2AllocatePool(NonPagedPool, BLOCK_SIZE, EXT2_DATA_MAGIC);
        if (!Zeros) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlZeroMemory(Zeros, BLOCK_SIZE);

        Status = Ext2BuildExtents(IrpContext, Vcb, Mcb, (ULONGLONG)Block[i],
                                  BLOCK_SIZE, TRUE, &Chain);
        if (NT_SUCCESS(Status) && Chain) {
            Status = Ext2ZeroDisk(Vcb, IRP_MJ_WRITE, Zeros, Chain->Lba,
                                  BLOCK_SIZE);
        }
        if (Chain) {
            Ext2DestroyExtentChain(Chain);
        }
        Ext2FreePool(Zeros, EXT2_DATA_MAGIC);
    }

    return Status;
}

/* Are all the blocks of this part of a file known to be allocated and written ? */
BOOLEAN
Ext2IsRangeMapped (
    IN PEXT2_VCB        Vcb,
    IN PEXT2_MCB        Mcb,
    IN LONGLONG         Offset,
    IN ULONG            Length
    )
{
    ULONG       Start = (ULONG)(Offset >> BLOCK_BITS);
    ULONG       End = (ULONG)((Offset + Length + BLOCK_SIZE - 1) >> BLOCK_BITS);
    ULONG       Mapped;
    ULONGLONG   Block;

    while (Start < End) {
        Block = Mapped = 0;
        if (!IsZoneInited(Mcb) ||
            !Ext2LookupBlockExtent(Vcb, Mcb, Start, &Block, &Mapped) ||
            Block == 0 || Mapped == 0) {
            return FALSE;
        }
        Start += min(Mapped, End - Start);
    }

    return TRUE;
}

/* Are the blocks of this part of a file allocated, or kept free for it ? */
BOOLEAN
Ext2IsRangeReady (
    IN PEXT2_VCB        Vcb,
    IN PEXT2_MCB        Mcb,
    IN LONGLONG         Offset,
    IN ULONG            Length
    )
{
    LONGLONG    Start = (LONGLONG)Mcb->PromisedStart << BLOCK_BITS;
    LONGLONG    End = (LONGLONG)Mcb->PromisedEnd << BLOCK_BITS;

    if (End > Start && Offset + Length > Start && Offset + Length <= End) {
        if (Offset >= Start) {
            return TRUE;
        }
        Length = (ULONG)(Start - Offset);
    }

    return Ext2IsRangeMapped(Vcb, Mcb, Offset, Length);
}

/* Allocate the blocks of the holes of a file before data is written there to the
   cache: later the volume could be full, and the data would be lost. The caller
   holds the main resource and the paging io resource exclusive. */
static NTSTATUS
Ext2FillHoles (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN LONGLONG             Offset,
    IN ULONG                Length
    )
{
    PEXT2_EXTENT    Chain, Extent, Next, New;
    LONGLONG        Start, End;
    ULONG           Size, Hole, Last, Done, Part;
    PVOID           Zeros;
    NTSTATUS        Status, ZeroStatus;

    Start = Offset - (Offset & (BLOCK_SIZE - 1));
    End = CEILING_ALIGNED(ULONGLONG, (ULONGLONG)(Offset + Length),
                          (ULONGLONG)BLOCK_SIZE);

    if (INODE_HAS_EXTENT(&Mcb->Inode)) {
        return Ext2FillExtentHoles(IrpContext, Vcb, Mcb,
                                   (ULONG)(Start >> BLOCK_BITS),
                                   (ULONG)(End >> BLOCK_BITS));
    }

    /* zeros on the disk would not be zeros in the file */
    if (IsInodeEncrypted(Vcb, &Mcb->Inode)) {
        return STATUS_SUCCESS;
    }

    /* the blocks after that will be allocated when the data is written */
    if (Mcb->PromisedEnd > Mcb->PromisedStart) {
        End = min(End, (LONGLONG)Mcb->PromisedStart << BLOCK_BITS);
        if (End <= Start) {
            return STATUS_SUCCESS;
        }
    }

    Size = (ULONG)(End - Start);
    Status = Ext2BuildExtents(IrpContext, Vcb, Mcb, (ULONGLONG)Start, Size,
                              FALSE, &Chain);
    if (!NT_SUCCESS(Status)) {
        if (Chain) {
            Ext2DestroyExtentChain(Chain);
        }
        return Status;
    }

    Zeros = Ext2AllocatePool(NonPagedPool, EXT2_ZERO_SIZE, EXT2_DATA_MAGIC);
    if (!Zeros) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    } else {
        RtlZeroMemory(Zeros, EXT2_ZERO_SIZE);
    }

    /* the holes are between the extents of the chain. Nothing marks new blocks
       as unwritten here, so they get zeros. */
    for (Next = Chain, Hole = 0; Hole < Size && NT_SUCCESS(Status);
         Next = Next ? Next->Next : NULL) {

        Last = Next ? Next->Offset : Size;
        if (Last > Hole) {
            Status = Ext2BuildExtents(IrpContext, Vcb, Mcb,
                                      (ULONGLONG)(Start + Hole), Last - Hole,
                                      TRUE, &New);
            ZeroStatus = STATUS_SUCCESS;
            for (Extent = New; Extent && NT_SUCCESS(ZeroStatus);
                 Extent = Extent->Next) {
                for (Done = 0; Done < Extent->Length && NT_SUCCESS(ZeroStatus);
                     Done += Part) {
                    Part = min(Extent->Length - Done, EXT2_ZERO_SIZE);
                    ZeroStatus = Ext2ZeroDisk(Vcb, IRP_MJ_WRITE, Zeros,
                                              Extent->Lba + Done, Part);
                }
            }
            if (New) {
                Ext2DestroyExtentChain(New);
            }
            if (NT_SUCCESS(Status)) {
                Status = ZeroStatus;
            }
        }
        Hole = Next ? Next->Offset + Next->Length : Size;
    }

    if (Zeros) {
        Ext2FreePool(Zeros, EXT2_DATA_MAGIC);
    }
    if (Chain) {
        Ext2DestroyExtentChain(Chain);
    }

    return Status;
}

/* A program that has mapped the file can have written after ValidDataLength.
   Write these pages, which moves ValidDataLength after them, before anything
   from there to Offset is zeroed. The caller owns the main resource. */
VOID
Ext2FlushMappedData (
    IN PEXT2_FCB        Fcb,
    IN LONGLONG         Offset
    )
{
    IO_STATUS_BLOCK     IoStatus;

    if (IsFlagOn(Fcb->Flags, FCB_MAPPED_TO_WRITE) &&
        Fcb->SectionObject.DataSectionObject != NULL &&
        Offset > Fcb->Header.ValidDataLength.QuadPart &&
        Fcb->Header.FileSize.QuadPart > Fcb->Header.ValidDataLength.QuadPart) {
        CcFlushCache(&Fcb->SectionObject, NULL, 0, &IoStatus);
    }
}

/* CcZeroData can raise STATUS_CANT_WAIT even if it is allowed to wait, when the
   file is written through and its pages are being written by somebody else */
NTSTATUS
Ext2ZeroCache (
    IN PFILE_OBJECT      FileObject,
    IN PLARGE_INTEGER    Start,
    IN PLARGE_INTEGER    End,
    IN BOOLEAN           Wait,
    OUT PBOOLEAN         Done
    )
{
    LARGE_INTEGER   From = *Start, To = *End;
    NTSTATUS        Status;
    ULONG           i;

    for (i = 0; i < 500; i++) {
        __try {
            *Done = CcZeroData(FileObject, &From, &To, Wait);
            return STATUS_SUCCESS;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Status = GetExceptionCode();
        }
        if (Status != STATUS_CANT_WAIT) {
            break;
        }
        Ext2Sleep(10);
    }

    DEBUG(DL_ERR, ("Ext2ZeroCache: failed with status %xh\n", Status));

    return Status;
}

BOOLEAN
Ext2ZeroData (
    IN PEXT2_IRP_CONTEXT IrpContext,
    IN PEXT2_VCB         Vcb,
    IN PFILE_OBJECT      FileObject,
    IN PLARGE_INTEGER    Start,
    IN PLARGE_INTEGER    End
    )
{
    PEXT2_FCB       Fcb;
    PBCB            Bcb;
    PVOID           Ptr;
    ULONG           Size;
    NTSTATUS        Status;
    BOOLEAN         rc = TRUE;

    ASSERT (End && Start && End->QuadPart > Start->QuadPart);
    Fcb = (PEXT2_FCB) FileObject->FsContext;

    /* skip data zero if we've already tracked unwritten part */
    if (0 == (  End->LowPart & (BLOCK_SIZE -1)) &&
        0 == (Start->LowPart & (BLOCK_SIZE -1))) {

        if (INODE_HAS_EXTENT(Fcb->Inode) || Ext2CanPromise(Vcb, Fcb->Mcb)) {
            return TRUE;
        } else {
#if !EXT2_PRE_ALLOCATION_SUPPORT
            return TRUE;
#endif
        }
    }

    /* clear data in range [Start, End) */
    Status = Ext2ZeroCache(FileObject, Start, End, Ext2CanIWait(), &rc);
    if (!NT_SUCCESS(Status)) {
        /* without the zeros, old data of the disk would become valid */
        ExRaiseStatus(Status);
    }

    return rc;
}

/* If the device can be unplugged, its own cache must not keep what is written by
   the user or by a flush. As in fastfat, only the lazy writer doesn't care. */
static VOID
Ext2SetWriteThrough(IN PEXT2_IRP_CONTEXT IrpContext, IN PEXT2_VCB Vcb)
{
    if (IsFlagOn(Vcb->Flags, VCB_DEFERRED_FLUSH) &&
        IoGetTopLevelIrp() != (PIRP)FSRTL_CACHE_TOP_LEVEL_IRP) {
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH);
    }
}

VOID
Ext2DeferWrite(IN PEXT2_IRP_CONTEXT IrpContext, PIRP Irp)
{
    ASSERT(IrpContext->Irp == Irp);

    Ext2QueueRequest(IrpContext);
}

NTSTATUS
Ext2WriteVolume (IN PEXT2_IRP_CONTEXT IrpContext)
{
    NTSTATUS            Status = STATUS_UNSUCCESSFUL;

    PEXT2_VCB           Vcb = NULL;
    PEXT2_CCB           Ccb = NULL;
    PEXT2_FCBVCB        FcbOrVcb = NULL;
    PFILE_OBJECT        FileObject = NULL;

    PDEVICE_OBJECT      DeviceObject = NULL;

    PIRP                Irp = NULL;
    PIO_STACK_LOCATION  IoStackLocation = NULL;

    ULONG               Length;
    LARGE_INTEGER       ByteOffset;

    BOOLEAN             PagingIo = FALSE;
    BOOLEAN             Nocache = FALSE;
    BOOLEAN             SynchronousIo = FALSE;
    BOOLEAN             MainResourceAcquired = FALSE;

    BOOLEAN             bDeferred = FALSE;

    PUCHAR              Buffer = NULL;
    PEXT2_EXTENT        Chain = NULL;
    EXT2_EXTENT         BlockArray;

    __try {

        ASSERT(IrpContext);
        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;
        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        ASSERT(Vcb != NULL);
        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

        FileObject = IrpContext->FileObject;
        FcbOrVcb = (PEXT2_FCBVCB) FileObject->FsContext;
        ASSERT(FcbOrVcb);

        if (!(FcbOrVcb->Identifier.Type == EXT2VCB && (PVOID)FcbOrVcb == (PVOID)Vcb)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        Ccb = (PEXT2_CCB) FileObject->FsContext2;
        Irp = IrpContext->Irp;
        IoStackLocation = IoGetCurrentIrpStackLocation(Irp);

        Length = IoStackLocation->Parameters.Write.Length;
        ByteOffset = IoStackLocation->Parameters.Write.ByteOffset;

        PagingIo = IsFlagOn(Irp->Flags, IRP_PAGING_IO);
        Nocache = IsFlagOn(Irp->Flags, IRP_NOCACHE) || (Ccb != NULL);
        SynchronousIo = IsFlagOn(FileObject->Flags, FO_SYNCHRONOUS_IO);

        if (PagingIo) {
            ASSERT(Nocache);
        }

        if (Nocache) {
            Ext2SetWriteThrough(IrpContext, Vcb);
        }

        DEBUG(DL_INF, ("Ext2WriteVolume: Off=%I64xh Len=%xh Paging=%xh Nocache=%xh\n",
                       ByteOffset.QuadPart, Length, PagingIo, Nocache));

        if (Length == 0) {
            Irp->IoStatus.Information = 0;
            Status = STATUS_SUCCESS;
            __leave;
        }

        if (Nocache &&
                (ByteOffset.LowPart & (SECTOR_SIZE - 1) ||
                 Length & (SECTOR_SIZE - 1))) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        if (FlagOn(IrpContext->MinorFunction, IRP_MN_DPC)) {
            ClearFlag(IrpContext->MinorFunction, IRP_MN_DPC);
            Status = STATUS_PENDING;
            __leave;
        }

        if (ByteOffset.QuadPart >=
                Vcb->PartitionInformation.PartitionLength.QuadPart  ) {
            Irp->IoStatus.Information = 0;
            Status = STATUS_END_OF_FILE;
            __leave;
        }

        if (!Nocache) {

            BOOLEAN bAgain = IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_DEFERRED);
            BOOLEAN bWait  = IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
            BOOLEAN bQueue = IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_REQUEUED);

            if ( !CcCanIWrite(
                        FileObject,
                        Length,
                        (bWait && bQueue),
                        bAgain ) ) {

                Status = Ext2LockUserBuffer(
                             IrpContext->Irp,
                             Length,
                             IoReadAccess);
                if (NT_SUCCESS(Status)) {
                    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_DEFERRED);
                    CcDeferWrite( FileObject,
                                  (PCC_POST_DEFERRED_WRITE)Ext2DeferWrite,
                                  IrpContext,
                                  Irp,
                                  Length,
                                  bAgain );

                    bDeferred = TRUE;
                    Status = STATUS_PENDING;

                    __leave;
                }
            }
        }

        /*
         * User direct volume access
         */

        if (Ccb != NULL && !PagingIo) {

            if (!FlagOn(Ccb->Flags, CCB_VOLUME_DASD_PURGE)) {

                if (!FlagOn(Vcb->Flags, VCB_VOLUME_LOCKED)) {
                    Ext2JournalSync(Vcb, FALSE);
                    Status = Ext2PurgeVolume( Vcb, TRUE);
                    if (!NT_SUCCESS(Status)) {
                        __leave;
                    }
                }

                SetFlag(Ccb->Flags, CCB_VOLUME_DASD_PURGE);
            }

            if (!IsFlagOn(Ccb->Flags, CCB_ALLOW_EXTENDED_DASD_IO)) {
                if (ByteOffset.QuadPart + Length > Vcb->Header.FileSize.QuadPart) {
                    Length = (ULONG)(Vcb->Header.FileSize.QuadPart - ByteOffset.QuadPart);
                }
            }

        } else if (Nocache && !PagingIo && (Vcb->SectionObject.DataSectionObject != NULL))  {

            ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
            MainResourceAcquired = TRUE;

            ExAcquireSharedStarveExclusive(&Vcb->PagingIoResource, TRUE);
            ExReleaseResourceLite(&Vcb->PagingIoResource);

            CcFlushCache( &(Vcb->SectionObject),
                          &ByteOffset,
                          Length,
                          &(Irp->IoStatus));

            if (!NT_SUCCESS(Irp->IoStatus.Status))  {
                Status = Irp->IoStatus.Status;
                __leave;
            }

            ExAcquireSharedStarveExclusive(&Vcb->PagingIoResource, TRUE);
            ExReleaseResourceLite(&Vcb->PagingIoResource);

            CcPurgeCacheSection( &(Vcb->SectionObject),
                                 (PLARGE_INTEGER)&(ByteOffset),
                                 Length,
                                 FALSE );

            ExReleaseResourceLite(&Vcb->MainResource);
            MainResourceAcquired = FALSE;
        }

        if ( (ByteOffset.QuadPart + Length) > Vcb->Header.FileSize.QuadPart) {
            Length = (ULONG)(Vcb->Header.FileSize.QuadPart - ByteOffset.QuadPart);
        }

        if (!Nocache) {

            if (FlagOn(IrpContext->MinorFunction, IRP_MN_MDL)) {

                CcPrepareMdlWrite (
                    Vcb->Volume,
                    &ByteOffset,
                    Length,
                    &Irp->MdlAddress,
                    &Irp->IoStatus );

                Status = Irp->IoStatus.Status;

            } else {

                Buffer = Ext2GetUserBuffer(Irp);
                if (Buffer == NULL) {
                    DbgBreak();

                    Status = STATUS_INVALID_USER_BUFFER;
                    __leave;
                }

                CcCopyWrite(Vcb->Volume, (PLARGE_INTEGER)(&ByteOffset), Length, TRUE, Buffer);

                Status = Irp->IoStatus.Status;
                Ext2AddVcbExtent(Vcb, ByteOffset.QuadPart, (LONGLONG)Length);
            }

            if (NT_SUCCESS(Status)) {
                Irp->IoStatus.Information = Length;
            }

        } else if (PagingIo) {

            LONGLONG            DirtyStart;
            LONGLONG            DirtyLba;
            LONGLONG            DirtyLength;
            LONGLONG            RemainLength;

            PEXT2_EXTENT        Extent = NULL;
            PEXT2_EXTENT        List = NULL;

            Length &= ~((ULONG)SECTOR_SIZE - 1);

            Status = Ext2LockUserBuffer(IrpContext->Irp, Length, IoReadAccess);
            if (!NT_SUCCESS(Status)) {
                __leave;
            }

            DirtyLba = ByteOffset.QuadPart;
            RemainLength = (LONGLONG) Length;

            ASSERT(Length >= SECTOR_SIZE);

            if (IsVcbJournaling(Vcb)) {

                /* only a commit can write the metadata to the disk */
                Buffer = Ext2GetUserBuffer(Irp);
                if (Buffer == NULL) {
                    Status = STATUS_FILE_LOCK_CONFLICT;
                    __leave;
                }

                Status = Ext2JournalStash(Vcb, ByteOffset.QuadPart,
                                          Length, Buffer);
                if (NT_SUCCESS(Status)) {
                    Irp->IoStatus.Information = Length;
                }
                __leave;
            }

            while (RemainLength > 0) {

                DirtyStart = DirtyLba;
                ASSERT(DirtyStart >= ByteOffset.QuadPart);
                ASSERT(DirtyStart <= ByteOffset.QuadPart + Length);

                if (Ext2LookupVcbExtent(Vcb, DirtyStart, &DirtyLba, &DirtyLength)) {

                    if (DirtyLba == -1) {

                        DirtyLba = DirtyStart + DirtyLength;
                        if (ByteOffset.QuadPart + Length > DirtyLba) {
                            RemainLength = ByteOffset.QuadPart + Length - DirtyLba;
                            ASSERT(DirtyStart >= ByteOffset.QuadPart);
                            ASSERT(DirtyStart <= ByteOffset.QuadPart + Length);
                        } else {
                            RemainLength = 0;
                        }
                        continue;
                    }

                    ASSERT(DirtyLba <= DirtyStart);
                    Extent = Ext2AllocateExtent();

                    if (!Extent) {
                        DEBUG(DL_ERR, ( "Ex2WriteVolume: failed to allocate Extent\n"));
                        Status = STATUS_INSUFFICIENT_RESOURCES;
                        __leave;
                    }

                    Extent->Irp = NULL;
                    Extent->Lba = DirtyStart;
                    Extent->Offset = (ULONG)( DirtyStart + Length -
                                              RemainLength - DirtyLba );
                    ASSERT(Extent->Offset <= Length);

                    if (DirtyLba + DirtyLength >= DirtyStart + RemainLength) {
                        Extent->Length = (ULONG)( DirtyLba +
                                                  RemainLength -
                                                  DirtyStart );
                        ASSERT(Extent->Length <= Length);
                        RemainLength = 0;
                    } else {
                        Extent->Length = (ULONG)(DirtyLength + DirtyLba - DirtyStart);
                        RemainLength = RemainLength - Extent->Length;
/*
                        RemainLength =  (DirtyStart + RemainLength) -
                                        (DirtyLba + DirtyLength);
*/
                        ASSERT(RemainLength <= (LONGLONG)Length);
                        ASSERT(Extent->Length <= Length);
                    }

                    ASSERT(Extent->Length >= SECTOR_SIZE);
                    DirtyLba = DirtyStart + Extent->Length;

                    if (List) {
                        List->Next = Extent;
                        List = Extent;
                    } else {
                        Chain = List = Extent;
                    }

                } else {

                    if (RemainLength > SECTOR_SIZE) {
                        DirtyLba = DirtyStart + SECTOR_SIZE;
                        RemainLength -= SECTOR_SIZE;
                    } else {
                        RemainLength = 0;
                    }
                }
            }

            if (Chain) {
                Status = Ext2ReadWriteBlocks(IrpContext,
                                             Vcb,
                                             Chain,
                                             Length );
                Irp = IrpContext->Irp;

                if (NT_SUCCESS(Status)) {
                    for (Extent = Chain; Extent != NULL; Extent = Extent->Next) {
                        Ext2RemoveVcbExtent(Vcb, Extent->Lba, Extent->Length);
                    }
                }

                if (!Irp) {
                    __leave;
                }

            } else {

                Irp->IoStatus.Information = Length;
                Status = STATUS_SUCCESS;
                __leave;
            }

        } else {

            Length &= ~((ULONG)SECTOR_SIZE - 1);

            Status = Ext2LockUserBuffer(
                         IrpContext->Irp,
                         Length,
                         IoWriteAccess );

            if (!NT_SUCCESS(Status)) {
                __leave;
            }

            BlockArray.Irp = NULL;
            BlockArray.Lba = ByteOffset.QuadPart;
            BlockArray.Offset = 0;
            BlockArray.Length = Length;
            BlockArray.Next = NULL;

            Status = Ext2ReadWriteBlocks(IrpContext,
                                         Vcb,
                                         &BlockArray,
                                         Length );

            if (NT_SUCCESS(Status)) {
                Irp->IoStatus.Information = Length;
            }

            Irp = IrpContext->Irp;
            if (!Irp) {
                __leave;
            }
        }

    } __finally {

        if (MainResourceAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }

        if (!IrpContext->ExceptionInProgress) {

            if (Irp) {

                if (Status == STATUS_PENDING) {

                    if (!bDeferred) {
                        Status = Ext2LockUserBuffer(
                                     IrpContext->Irp,
                                     Length,
                                     IoReadAccess );

                        if (NT_SUCCESS(Status)) {
                            Status = Ext2QueueRequest(IrpContext);
                        } else {
                            Status = Ext2CompleteIrpContext(IrpContext, Status);
                        }
                    }

                } else {

                    if (NT_SUCCESS(Status)) {

                        if (SynchronousIo && !PagingIo) {
                            FileObject->CurrentByteOffset.QuadPart =
                                ByteOffset.QuadPart + Irp->IoStatus.Information;
                        }

                        if (!PagingIo) {
                            SetFlag(FileObject->Flags, FO_FILE_MODIFIED);
                        }
                    }

                    Status = Ext2CompleteIrpContext(IrpContext, Status);
                }

            } else {

                Ext2FreeIrpContext(IrpContext);
            }
        }

        if (Chain) {
            Ext2DestroyExtentChain(Chain);
        }
    }

    return Status;
}

/* Is this block of a page in a hole of the file, and has the page only zeros
   for it? */
static BOOLEAN
Ext2IsEmptyBlock (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN LONGLONG             Offset,
    IN PUCHAR               Buffer,
    IN ULONG                Length
    )
{
    ULONGLONG   Block = 0;
    ULONG       Mapped = 0;
    ULONG       i;

    for (i = 0; i < Length; i++) {
        if (Buffer[i]) {
            return FALSE;
        }
    }

    return !Ext2IsRangeMapped(Vcb, Mcb, Offset, Length) &&
           NT_SUCCESS(Ext2BlockMap(IrpContext, Vcb, Mcb,
                                   (ULONG)(Offset >> BLOCK_BITS), FALSE,
                                   &Block, &Mapped)) && Block == 0;
}

/* The cache writes whole pages. When the blocks are smaller, a page can have
   blocks that no program has written. They stay holes: there may be no space
   for them any more, and then the data next to them would be lost. */
static NTSTATUS
Ext2BuildPageExtents (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN LONGLONG             Offset,
    IN PUCHAR               Buffer,
    IN ULONG                Size,
    OUT PEXT2_EXTENT *      Chain
    )
{
    PEXT2_EXTENT   *Last = Chain;
    PEXT2_EXTENT    Part;
    ULONG           Start, End;
    NTSTATUS        Status = STATUS_SUCCESS;

    *Chain = NULL;

    for (Start = 0; Start < Size && NT_SUCCESS(Status); Start = End) {

        End = Start;
        while (End < Size &&
               !Ext2IsEmptyBlock(IrpContext, Vcb, Mcb, Offset + End,
                                 Buffer + End, min(BLOCK_SIZE, Size - End))) {
            End += min(BLOCK_SIZE, Size - End);
        }

        if (End == Start) {
            End += min(BLOCK_SIZE, Size - End);
            continue;
        }

        Status = Ext2BuildExtents(IrpContext, Vcb, Mcb,
                                  (ULONGLONG)(Offset + Start), End - Start,
                                  TRUE, &Part);
        *Last = Part;
        for (; Part; Part = Part->Next) {
            Part->Offset += Start;
            Last = &Part->Next;
        }
    }

    return Status;
}

NTSTATUS
Ext2WriteInode (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN ULONGLONG            Offset,
    IN PVOID                Buffer,
    IN ULONG                Size,
    IN BOOLEAN              bDirectIo,
    OUT PULONG              BytesWritten
    )
{
    PEXT2_EXTENT    Chain = NULL;
    NTSTATUS        Status = STATUS_UNSUCCESSFUL;

    __try {

        if (BytesWritten) {
            *BytesWritten = 0;
        }

        if (bDirectIo && IsInodeEncrypted(Vcb, &Mcb->Inode)) {
            Buffer = Ext2GetUserBuffer(IrpContext->Irp);
            if (Buffer) {
                Status = Ext2CryptWriteFile(IrpContext, Vcb, Mcb, Offset, Buffer, Size);
            } else {
                Status = STATUS_INSUFFICIENT_RESOURCES;
            }
            __leave;
        }

        if (bDirectIo && BLOCK_SIZE < PAGE_SIZE &&
            !S_ISDIR(Mcb->Inode.i_mode) &&
            IsFlagOn(IrpContext->Irp->Flags, IRP_PAGING_IO) &&
            (Offset & (BLOCK_SIZE - 1)) == 0 &&
            !Ext2IsRangeMapped(Vcb, Mcb, (LONGLONG)Offset, Size)) {
            Buffer = Ext2GetUserBuffer(IrpContext->Irp);
        }

        if (bDirectIo && Buffer) {
            Status = Ext2BuildPageExtents(IrpContext, Vcb, Mcb,
                                          (LONGLONG)Offset, (PUCHAR)Buffer,
                                          Size, &Chain);
        } else {
            Status = Ext2BuildExtents (
                         IrpContext,
                         Vcb,
                         Mcb,
                         Offset,
                         Size,
                         S_ISDIR(Mcb->Inode.i_mode) ? FALSE : TRUE,
                         &Chain
                     );
        }

        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        if (Chain == NULL) {
            Status = STATUS_SUCCESS;
            __leave;
        }

        if (bDirectIo) {

            ASSERT(IrpContext != NULL);

            //
            // We assume the offset is aligned.
            //

            Status = Ext2ReadWriteBlocks(
                         IrpContext,
                         Vcb,
                         Chain,
                         Size
                     );

        } else {

            PEXT2_EXTENT Extent;
            for (Extent = Chain; Extent != NULL; Extent = Extent->Next) {

                if ( !Ext2SaveBuffer(
                            IrpContext,
                            Vcb,
                            Extent->Lba,
                            Extent->Length,
                            (PVOID)((PUCHAR)Buffer + Extent->Offset)
                        )) {
                    __leave;
                }
            }

            if (IsFlagOn(Vcb->Flags, VCB_FLOPPY_DISK)) {

                DEBUG(DL_FLP, ("Ext2WriteInode is starting FlushingDpc...\n"));
                Ext2StartFloppyFlushDpc(Vcb, NULL, NULL);
            }

            Status = STATUS_SUCCESS;
        }

    } __finally {

        if (Chain) {
            Ext2DestroyExtentChain(Chain);
        }

        if (NT_SUCCESS(Status) && BytesWritten) {
            *BytesWritten = Size;
        }
    }

    return Status;
}

/* A file opened for write-through: as with NTFS, its size and its blocks must be on
   the disk too before a write succeeds. The driver can set FO_WRITE_THROUGH itself
   for other files, so only the Ccb tells it. The caller must not hold the lock of
   the volume or of a file. */
static NTSTATUS
Ext2WriteThrough (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb
    )
{
    NTSTATUS    Status;
    BOOLEAN     bJournalLocked;

    if (IsVcbJournaling(Vcb)) {

        /* see Ext2JournalBeginRequest: this request is finished */
        bJournalLocked = (ExIsResourceAcquiredSharedLite(&Vcb->Journal.Lock) != 0);
        if (bJournalLocked) {
            Ext2JournalEnd(Vcb);
        }
        __try {
            Status = Ext2JournalSync(Vcb, FALSE);
        } __finally {
            if (bJournalLocked) {
                Ext2JournalBegin(Vcb, 0, TRUE);
            }
        }
        /* what was modified was dropped, so nothing was committed */
        if (NT_SUCCESS(Status) && IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED)) {
            Status = STATUS_VOLUME_DISMOUNTED;
        }

    } else {

        ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
        __try {
            Status = Ext2FlushVolume(IrpContext, Vcb, FALSE);
        } __finally {
            ExReleaseResourceLite(&Vcb->MainResource);
        }
    }

    /* The data can still be in the cache of the disk: Ext2JournalSync doesn't
       flush it when no metadata was modified. */
    if (NT_SUCCESS(Status)) {
        Status = Ext2FlushDisk(Vcb);
    }

    /* what the lazy writer has lost */
    return Ext2TellLoss(Vcb, IrpContext->FileObject, Status);
}

NTSTATUS
Ext2WriteFile(IN PEXT2_IRP_CONTEXT IrpContext)
{
    PEXT2_VCB           Vcb = NULL;
    PEXT2_FCB           Fcb = NULL;
    PEXT2_CCB           Ccb = NULL;
    PFILE_OBJECT        FileObject = NULL;

    PDEVICE_OBJECT      DeviceObject = NULL;

    PIRP                Irp = NULL;
    PIO_STACK_LOCATION  IoStackLocation = NULL;
    PUCHAR              Buffer = NULL;

    LARGE_INTEGER       ByteOffset;
    LONGLONG            OldFileSize = -1;
    ULONG               ReturnedLength = 0;
    ULONG               Length;

    NTSTATUS            Status = STATUS_UNSUCCESSFUL;

    BOOLEAN             OpPostIrp = FALSE;
    BOOLEAN             PagingIo = FALSE;
    BOOLEAN             Nocache = FALSE;
    BOOLEAN             SynchronousIo = FALSE;

    BOOLEAN             RecursiveWriteThrough = FALSE;
    BOOLEAN             CacheWriter = FALSE;
    BOOLEAN             MainResourceAcquired = FALSE;
    BOOLEAN             PagingIoResourceAcquired = FALSE;

    BOOLEAN             bDeferred = FALSE;
    BOOLEAN             UpdateFileValidSize = FALSE;
    BOOLEAN             FileSizesChanged = FALSE;
    BOOLEAN             rc;


    __try {

        ASSERT(IrpContext);
        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;
        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        ASSERT(Vcb != NULL);
        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

        FileObject = IrpContext->FileObject;
        Fcb = (PEXT2_FCB) FileObject->FsContext;
        Ccb = (PEXT2_CCB) FileObject->FsContext2;
        ASSERT(Fcb);
        ASSERT((Fcb->Identifier.Type == EXT2FCB) &&
               (Fcb->Identifier.Size == sizeof(EXT2_FCB)));

        Irp = IrpContext->Irp;
        IoStackLocation = IoGetCurrentIrpStackLocation(Irp);

        Length = IoStackLocation->Parameters.Write.Length;
        ByteOffset = IoStackLocation->Parameters.Write.ByteOffset;

        PagingIo = IsFlagOn(Irp->Flags, IRP_PAGING_IO);
        Nocache = IsFlagOn(Irp->Flags, IRP_NOCACHE);
        SynchronousIo = IsFlagOn(FileObject->Flags, FO_SYNCHRONOUS_IO);

        if (PagingIo) {
            ASSERT(Nocache);
        }

        if (Nocache) {
            Ext2SetWriteThrough(IrpContext, Vcb);
        }

        DEBUG(DL_INF, ("Ext2WriteFile: %wZ Offset=%I64xh Length=%xh Paging=%xh Nocache=%xh\n",
                       &Fcb->Mcb->ShortName, ByteOffset.QuadPart, Length, PagingIo, Nocache));

        if (IsSpecialFile(Fcb) || IsInodeSymLink(Fcb->Inode) ) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        if (IsFileDeleted(Fcb->Mcb) ||
            (IsSymLink(Fcb) && IsFileDeleted(Fcb->Mcb->Target)) ) {
            Status = STATUS_FILE_DELETED;
            __leave;
        }

        /* the key was loaded when the file was opened */
        if (IsInodeEncrypted(Vcb, Fcb->Inode) && !IsDirectory(Fcb) &&
            !Fcb->Mcb->Crypt) {
            Status = STATUS_FILE_ENCRYPTED;
            __leave;
        }

        if (Length == 0) {
            Irp->IoStatus.Information = 0;
            Status = STATUS_SUCCESS;
            __leave;
        }

        if (ByteOffset.LowPart == FILE_USE_FILE_POINTER_POSITION &&
            ByteOffset.HighPart == -1) {
            ByteOffset = FileObject->CurrentByteOffset;
        } else if (IsWritingToEof(ByteOffset)) {
            ByteOffset.QuadPart = Fcb->Header.FileSize.QuadPart;
        }

        if (Nocache && !PagingIo &&
            ( (ByteOffset.LowPart & (SECTOR_SIZE - 1)) ||
               (Length & (SECTOR_SIZE - 1))) ) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        if (FlagOn(IrpContext->MinorFunction, IRP_MN_DPC)) {
            ClearFlag(IrpContext->MinorFunction, IRP_MN_DPC);
            Status = STATUS_PENDING;
            __leave;
        }

        if (!Nocache) {

            BOOLEAN bAgain = IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_DEFERRED);
            BOOLEAN bWait  = IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
            BOOLEAN bQueue = IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_REQUEUED);

            if ( !CcCanIWrite(
                        FileObject,
                        Length,
                        (bWait && bQueue),
                        bAgain ) ) {

                Status = Ext2LockUserBuffer(
                             IrpContext->Irp,
                             Length,
                             IoReadAccess);

                if (NT_SUCCESS(Status)) {
                    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_DEFERRED);
                    CcDeferWrite( FileObject,
                                  (PCC_POST_DEFERRED_WRITE)Ext2DeferWrite,
                                  IrpContext,
                                  Irp,
                                  Length,
                                  bAgain );
                    bDeferred = TRUE;
                    Status = STATUS_PENDING;
                    __leave;
                }
            }
        }

        if (IsDirectory(Fcb) && !PagingIo) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        if (IsFlagOn(Irp->Flags, IRP_SYNCHRONOUS_PAGING_IO) && !IrpContext->IsTopLevel) {

            PIRP TopIrp;

            TopIrp = IoGetTopLevelIrp();

            if ( (ULONG_PTR)TopIrp > FSRTL_MAX_TOP_LEVEL_IRP_FLAG &&
                    NodeType(TopIrp) == IO_TYPE_IRP) {

                PIO_STACK_LOCATION IrpStack;

                IrpStack = IoGetCurrentIrpStackLocation(TopIrp);

                if ((IrpStack->MajorFunction == IRP_MJ_WRITE) &&
                    (IrpStack->FileObject->FsContext == FileObject->FsContext) &&
                    !FlagOn(TopIrp->Flags, IRP_NOCACHE) ) {

                    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH);
                    RecursiveWriteThrough = TRUE;
                }
            }
        }

        /* The cached writes move ValidDataLength themselves. But the same pages
           can have what a program wrote after it in a mapping of the file. */
        CacheWriter = (RecursiveWriteThrough || IsLazyWriter(Fcb)) &&
                      !IsFlagOn(Fcb->Flags, FCB_MAPPED_TO_WRITE);

        if (PagingIo) {

            if (!ExAcquireResourceSharedLite(&Fcb->PagingIoResource, TRUE)) {
                Status = STATUS_PENDING;
                __leave;
            }
            PagingIoResourceAcquired = TRUE;

            /* the disk could have been given back while waiting for the lock */
            if (FlagOn(Vcb->Flags, VCB_WRITES_STOPPED | VCB_DEVICE_REMOVED)) {
                Status = STATUS_TOO_LATE;
                __leave;
            }

            /* Only a part of a block is written, see Ext2ZeroNewBlocks below: the
               lazy writer must not write the data of the same block between the
               check and the zeros. Whole pages don't need this. */
            if (((ByteOffset.LowPart | Length) & (BLOCK_SIZE - 1)) &&
                !IsDirectory(Fcb)) {

                ExReleaseResourceLite(&Fcb->PagingIoResource);
                PagingIoResourceAcquired = FALSE;
                if (ExIsResourceAcquiredExclusiveLite(&Fcb->PagingIoResource) ||
                    !ExIsResourceAcquiredSharedLite(&Fcb->PagingIoResource)) {
                    ExAcquireResourceExclusiveLite(&Fcb->PagingIoResource, TRUE);
                } else {
                    ExAcquireResourceSharedLite(&Fcb->PagingIoResource, TRUE);
                }
                PagingIoResourceAcquired = TRUE;

                if (FlagOn(Vcb->Flags, VCB_WRITES_STOPPED | VCB_DEVICE_REMOVED)) {
                    Status = STATUS_TOO_LATE;
                    __leave;
                }

                /* the lock is kept until the data is on the disk */
                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
            }

            /* A page of a mapped file is written, but not those before it. They
               become valid too, so they must not have old data of the disk.
               Extents have a mark for the blocks that were never written, but
               not the block with ValidDataLength. */
            if ((!INODE_HAS_EXTENT(Fcb->Inode) ||
                 (Fcb->Header.ValidDataLength.LowPart & (BLOCK_SIZE - 1))) &&
                !IsDirectory(Fcb) && !CacheWriter &&
                ByteOffset.QuadPart > Fcb->Header.ValidDataLength.QuadPart &&
                ByteOffset.QuadPart < Fcb->Header.FileSize.QuadPart) {

                /* wait for the other pages that are being written, unless it's
                   this thread that has locked the file */
                ExReleaseResourceLite(&Fcb->PagingIoResource);
                PagingIoResourceAcquired = FALSE;
                if (ExIsResourceAcquiredExclusiveLite(&Fcb->PagingIoResource) ||
                    !ExIsResourceAcquiredSharedLite(&Fcb->PagingIoResource)) {
                    ExAcquireResourceExclusiveLite(&Fcb->PagingIoResource, TRUE);
                } else {
                    ExAcquireResourceSharedLite(&Fcb->PagingIoResource, TRUE);
                }
                PagingIoResourceAcquired = TRUE;

                if (FlagOn(Vcb->Flags, VCB_WRITES_STOPPED | VCB_DEVICE_REMOVED)) {
                    Status = STATUS_TOO_LATE;
                    __leave;
                }

                /* ValidDataLength has to be updated before the next one */
                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

                if (ByteOffset.QuadPart > Fcb->Header.ValidDataLength.QuadPart &&
                    ByteOffset.QuadPart < Fcb->Header.FileSize.QuadPart) {
                    LONGLONG ZeroEnd = ByteOffset.QuadPart;

                    if (INODE_HAS_EXTENT(Fcb->Inode)) {
                        ZeroEnd = CEILING_ALIGNED(ULONGLONG,
                            (ULONGLONG)Fcb->Header.ValidDataLength.QuadPart,
                            (ULONGLONG)BLOCK_SIZE);
                        ZeroEnd = min(ZeroEnd, ByteOffset.QuadPart);
                    }

                    Status = Ext2ZeroDiskRange(IrpContext, Vcb, Fcb->Mcb,
                                    Fcb->Header.ValidDataLength.QuadPart,
                                    ZeroEnd, FALSE);
                    if (!NT_SUCCESS(Status)) {
                        __leave;
                    }
                }
            }

            if ( (ByteOffset.QuadPart + Length) > Fcb->Header.FileSize.QuadPart) {

                /* write the last block until its end: what follows the end of
                   the file is zero in memory, but not on the disk */
                LONGLONG BlockEnd = CEILING_ALIGNED(ULONGLONG,
                    (ULONGLONG)Fcb->Header.FileSize.QuadPart,
                    (ULONGLONG)BLOCK_SIZE);

                if (ByteOffset.QuadPart >= Fcb->Header.AllocationSize.QuadPart ||
                    ByteOffset.QuadPart >= BlockEnd) {

                    Status = STATUS_SUCCESS;
                    Irp->IoStatus.Information = 0;
                    __leave;

                } else {

                    ReturnedLength = Length;
                    if (ByteOffset.QuadPart + Length > BlockEnd)
                        ReturnedLength = (ULONG)(BlockEnd - ByteOffset.QuadPart);
                    if (ByteOffset.QuadPart + Length > Fcb->Header.AllocationSize.QuadPart)
                        Length = (ULONG)(Fcb->Header.AllocationSize.QuadPart - ByteOffset.QuadPart);
                }

            } else {

                ReturnedLength = Length;
            }

        } else {

            if (!Ext2CheckFileAccess(Vcb, Fcb->Mcb, Ext2FileCanWrite)) {
                Status = STATUS_ACCESS_DENIED;
                __leave;
            }

            if (IsDirectory(Fcb)) {
                __leave;
            }

            if (!ExAcquireResourceExclusiveLite(&Fcb->MainResource, TRUE)) {
                Status = STATUS_PENDING;
                __leave;
            }
            MainResourceAcquired = TRUE;

            /* the cache of this file could have been purged for the last time */
            if (FlagOn(Vcb->Flags, VCB_DISMOUNTING | VCB_DEVICE_REMOVED)) {
                Status = STATUS_TOO_LATE;
                __leave;
            }

            /* Ext2WriteThrough needs the end of the write */
            if (Ccb != NULL && IsFlagOn(Ccb->Flags, CCB_WRITE_THROUGH)) {
                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
            }

            //
            //  Do flushing for such cases
            //
            if (Nocache && Ccb != NULL && Fcb->SectionObject.DataSectionObject != NULL)  {

                ExAcquireSharedStarveExclusive( &Fcb->PagingIoResource, TRUE);
                ExReleaseResourceLite(&Fcb->PagingIoResource);

                CcFlushCache( &(Fcb->SectionObject),
                              &ByteOffset,
                              CEILING_ALIGNED(ULONG, Length, BLOCK_SIZE),
                              &(Irp->IoStatus));
                ClearLongFlag(Fcb->Flags, FCB_FILE_MODIFIED);

                /* the other bytes of these pages are thrown away below */
                if ((ByteOffset.LowPart | Length) & (PAGE_SIZE - 1)) {
                    Irp->IoStatus.Status = Ext2CheckRefused(Vcb, Fcb,
                                               ByteOffset.QuadPart, Length,
                                               Irp->IoStatus.Status);

                    /* the cache can have the only copy of them */
                    if (NT_SUCCESS(Irp->IoStatus.Status) &&
                        Ext2IsStale(Fcb, ByteOffset.QuadPart, Length)) {
                        Irp->IoStatus.Status = Fcb->Refused.Status;
                    }
                }

                if (!NT_SUCCESS(Irp->IoStatus.Status)) {
                    Status = Irp->IoStatus.Status;
                    __leave;
                }

                ExAcquireSharedStarveExclusive( &Fcb->PagingIoResource, TRUE);
                ExReleaseResourceLite(&Fcb->PagingIoResource);

                CcPurgeCacheSection( &(Fcb->SectionObject),
                                     &(ByteOffset),
                                     CEILING_ALIGNED(ULONG, Length, BLOCK_SIZE),
                                     FALSE );
            }

            if (!FsRtlCheckLockForWriteAccess(&Fcb->FileLockAnchor, Irp)) {
                Status = STATUS_FILE_LOCK_CONFLICT;
                __leave;
            }

            if (Ccb != NULL) {

                Status = FsRtlCheckOplock( &Fcb->Oplock,
                                           Irp,
                                           IrpContext,
                                           Ext2OplockComplete,
                                           Ext2LockIrp );

                if (Status != STATUS_SUCCESS) {
                    OpPostIrp = TRUE;
                    __leave;
                }

                //
                //  Set the flag indicating if Fast I/O is possible
                //

                Fcb->Header.IsFastIoPossible = Ext2IsFastIoPossible(Fcb);
            }

            /* before the file is extended: what follows its end in the last
               mapped page isn't data */
            Ext2FlushMappedData(Fcb, ByteOffset.QuadPart);

            //
            //  Extend the inode size when the i/o is beyond the file end ?
            //

            if ((ByteOffset.QuadPart + Length) > Fcb->Header.FileSize.QuadPart) {

                LARGE_INTEGER AllocationSize, Last;
                LONGLONG      Ahead;

                /* if the request has to be done again, FileSize could already be
                   the new one: don't append the data after it */
                IoStackLocation->Parameters.Write.ByteOffset = ByteOffset;

                if (!ExAcquireResourceExclusiveLite(&Fcb->PagingIoResource, TRUE)) {
                    Status = STATUS_PENDING;
                    __leave;
                }
                PagingIoResourceAcquired = TRUE;

                /* let this irp wait, since it has to be synchronous */
                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

                Last.QuadPart = Fcb->Header.AllocationSize.QuadPart;
                AllocationSize.QuadPart = (LONGLONG)(ByteOffset.QuadPart + Length);
                AllocationSize.QuadPart = CEILING_ALIGNED(ULONGLONG,
                                          (ULONGLONG)AllocationSize.QuadPart,
                                          (ULONGLONG)BLOCK_SIZE);

                /* A program that writes small blocks one after the other: as
                   fastfat does, allocate up to 32 times more in advance. The
                   blocks are marked as unwritten, and cleanup frees the rest.
                   Not for indirect blocks, which don't have this mark. */
                if (!Nocache && INODE_HAS_EXTENT(Fcb->Inode) &&
                    ByteOffset.QuadPart >= EXT2_ALLOC_AHEAD_MIN &&
                    ByteOffset.QuadPart <= Fcb->Header.FileSize.QuadPart) {

                    if (IsFlagOn(Fcb->Flags, FCB_ALLOC_AHEAD) &&
                        AllocationSize.QuadPart <= Last.QuadPart) {
                        goto allocated;
                    }

                    Ahead = (AllocationSize.QuadPart - Last.QuadPart) * 32;
                    if (Ahead > EXT2_ALLOC_AHEAD_MAX) {
                        Ahead = EXT2_ALLOC_AHEAD_MAX;
                    }
                    if (Last.QuadPart + Ahead > AllocationSize.QuadPart &&
                        Last.QuadPart + Ahead < (LONGLONG)Vcb->max_bytes &&
                        ext3_free_blocks_count(SUPER_BLOCK) / 64 >
                            (ULONGLONG)(Ahead >> BLOCK_BITS)) {
                        AllocationSize.QuadPart = Last.QuadPart + Ahead;
                        SetLongFlag(Fcb->Flags, FCB_ALLOC_AHEAD);
                    }
                }

                /* tell Ext2ExpandFile to allocate unwritten extents, or only
                   to promise blocks to indirect files, otherwise we might get
                   garbage data in holes */
                IrpContext->MajorFunction += IRP_MJ_MAXIMUM_FUNCTION;
                Status = Ext2ExpandFile(IrpContext, Vcb, Fcb->Mcb, &AllocationSize);
                IrpContext->MajorFunction -= IRP_MJ_MAXIMUM_FUNCTION;
                if (AllocationSize.QuadPart > Last.QuadPart) {
                    Fcb->Header.AllocationSize.QuadPart = AllocationSize.QuadPart;
                    SetLongFlag(Fcb->Flags, FCB_ALLOC_IN_WRITE);
                }

                /* not enough space: don't write only a part of the data, many
                   programs don't notice that */
                if (ByteOffset.QuadPart + Length > Fcb->Header.AllocationSize.QuadPart) {
                    if (NT_SUCCESS(Status)) {
                        Status = STATUS_DISK_FULL;
                    }
                    Ext2FreeNewBlocks(IrpContext, Vcb, Fcb, Last.QuadPart);
                }

            allocated:

                ExReleaseResourceLite(&Fcb->PagingIoResource);
                PagingIoResourceAcquired = FALSE;

                if (ByteOffset.QuadPart + Length > Fcb->Header.AllocationSize.QuadPart) {
                    __leave;
                }

                if (Nocache) {
                    OldFileSize = Fcb->Header.FileSize.QuadPart;
                }
                Fcb->Header.FileSize.QuadPart = Fcb->Inode->i_size = ByteOffset.QuadPart + Length;
                Ext2SaveInode(IrpContext, Vcb, Fcb->Inode);

                if (CcIsFileCached(FileObject)) {
                    CcSetFileSizes(FileObject, (PCC_FILE_SIZES)(&(Fcb->Header.AllocationSize)));
                }

                FileObject->Flags |= FO_FILE_SIZE_CHANGED | FO_FILE_MODIFIED;
                FileSizesChanged = TRUE;

                if (Fcb->Header.FileSize.QuadPart >= 0x80000000 &&
                        !IsFlagOn(SUPER_BLOCK->s_feature_ro_compat, EXT2_FEATURE_RO_COMPAT_LARGE_FILE)) {
                    SetFlag(SUPER_BLOCK->s_feature_ro_compat, EXT2_FEATURE_RO_COMPAT_LARGE_FILE);
                    Ext2SaveSuper(IrpContext, Vcb);
                }

                DEBUG(DL_IO, ("Ext2WriteFile: expanding %wZ to FS: %I64xh FA: %I64xh\n",
                              &Fcb->Mcb->ShortName, Fcb->Header.FileSize.QuadPart,
                              Fcb->Header.AllocationSize.QuadPart));
            }

            /* What follows ValidDataLength has its blocks: this driver made the
               file longer since it was opened. */
            if (!Nocache &&
                ByteOffset.QuadPart < Fcb->Header.ValidDataLength.QuadPart &&
                !Ext2IsRangeReady(Vcb, Fcb->Mcb, ByteOffset.QuadPart, Length)) {

                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
                ExAcquireResourceExclusiveLite(&Fcb->PagingIoResource, TRUE);
                PagingIoResourceAcquired = TRUE;

                Status = Ext2FillHoles(IrpContext, Vcb, Fcb->Mcb,
                                       ByteOffset.QuadPart, Length);
                Ext2VerifyAndRetry(IrpContext, Vcb, Status);

                ExReleaseResourceLite(&Fcb->PagingIoResource);
                PagingIoResourceAcquired = FALSE;

                if (!NT_SUCCESS(Status)) {
                    __leave;
                }
            }

            ReturnedLength = Length;
        }

        if (!Nocache) {

            if (FileObject->PrivateCacheMap == NULL) {
                CcInitializeCacheMap(
                    FileObject,
                    (PCC_FILE_SIZES)(&Fcb->Header.AllocationSize),
                    FALSE,
                    &Ext2Global->CacheManagerCallbacks,
                    Fcb );

                CcSetReadAheadGranularity(
                    FileObject,
                    READ_AHEAD_GRANULARITY );

                /* The device can be unplugged while the file is still opened.
                   Do as fastfat: large transfers are written through, a small
                   one is written one second later. */
                if (IsFlagOn(Vcb->Flags, VCB_DEFERRED_FLUSH) &&
                    !IsFlagOn(FileObject->Flags, FO_WRITE_THROUGH)) {

                    if ((ByteOffset.LowPart & (PAGE_SIZE - 1)) == 0 &&
                        Length >= PAGE_SIZE) {
                        SetFlag(FileObject->Flags, FO_WRITE_THROUGH);
                    } else {
                        Ext2StartFloppyFlushDpc(NULL, Fcb, FileObject);
                    }
                }
            }

            if (ByteOffset.QuadPart > Fcb->Header.ValidDataLength.QuadPart) {

                /* let this irp wait, since it has to be synchronous */
                SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

                rc = Ext2ZeroData(IrpContext, Vcb, FileObject,
                                  &Fcb->Header.ValidDataLength, &ByteOffset);
                if (!rc) {
                    Status = STATUS_PENDING;
                    DbgBreak();
                    __leave;
                }
            }

            if (FlagOn(IrpContext->MinorFunction, IRP_MN_MDL)) {

                CcPrepareMdlWrite(
                    FileObject,
                    &ByteOffset,
                    Length,
                    &Irp->MdlAddress,
                    &Irp->IoStatus );

                Status = Irp->IoStatus.Status;

            } else {

                Buffer = Ext2GetUserBuffer(Irp);
                if (Buffer == NULL) {
                    DbgBreak();
                    Status = STATUS_INVALID_USER_BUFFER;
                    __leave;
                }

                CcCopyWrite(FileObject, &ByteOffset, Length, TRUE, Buffer);

                Status = STATUS_SUCCESS;
            }

            /* also for an MDL, that is filled later: otherwise its data would be
               read as zeros, and never become a part of the file */
            if (NT_SUCCESS(Status) &&
                ByteOffset.QuadPart + Length > Fcb->Header.ValidDataLength.QuadPart ) {

                if (Fcb->Header.FileSize.QuadPart < ByteOffset.QuadPart + Length) {
                    Fcb->Header.ValidDataLength.QuadPart = Fcb->Header.FileSize.QuadPart;
                } else {
                    if (Fcb->Header.ValidDataLength.QuadPart < ByteOffset.QuadPart + Length)
                        Fcb->Header.ValidDataLength.QuadPart = ByteOffset.QuadPart + Length;
                }

                CcSetFileSizes(FileObject, (PCC_FILE_SIZES)(&(Fcb->Header.AllocationSize)));
                FileSizesChanged = TRUE;
            }

            if (NT_SUCCESS(Status)) {
                Irp->IoStatus.Information = Length;
                if (IsFlagOn(Vcb->Flags, VCB_FLOPPY_DISK)) {
                    DEBUG(DL_FLP, ("Ext2WriteFile is starting FlushingDpc...\n"));
                    Ext2StartFloppyFlushDpc(Vcb, Fcb, FileObject);
                }
            }

        } else {

            if (!PagingIo && !RecursiveWriteThrough && !IsLazyWriter(Fcb)) {
                if (ByteOffset.QuadPart + Length > Fcb->Header.ValidDataLength.QuadPart ||
                    ((ByteOffset.LowPart | Length) & (BLOCK_SIZE - 1))) {

                    /* let this irp wait, since it has to be synchronous */
                    SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

                    /* The cache isn't used to write the zeros: CcZeroData can
                       only start at a sector if the file is not cached, and
                       the pages that it leaves in the cache would hide the
                       data written to the disk. */
                    if (ByteOffset.QuadPart > Fcb->Header.ValidDataLength.QuadPart &&
                        Fcb->SectionObject.DataSectionObject != NULL) {
                        Ext2FlushCache(Fcb, NULL, 0, &Irp->IoStatus);
                        if (!NT_SUCCESS(Irp->IoStatus.Status)) {
                            Status = Irp->IoStatus.Status;
                            __leave;
                        }
                        if (Ext2IsStale(Fcb, 0, MAXLONGLONG)) {
                            LARGE_INTEGER   Zero;

                            /* the cache can have the only copy of a lost page:
                               drop only what follows the valid data */
                            Zero.QuadPart = Fcb->Header.ValidDataLength.QuadPart &
                                            ~((LONGLONG)PAGE_SIZE - 1);
                            if (Ext2IsStale(Fcb, Zero.QuadPart, MAXLONGLONG - Zero.QuadPart)) {
                                Status = Fcb->Refused.Status;
                                __leave;
                            }
                            CcPurgeCacheSection(&Fcb->SectionObject, &Zero, 0, FALSE);
                        } else {
                            CcPurgeCacheSection(&Fcb->SectionObject, NULL, 0, FALSE);
                        }
                    }

                    /* before the resource, since this can read from a file */
                    Status = Ext2LockUserBuffer(Irp, Length, IoReadAccess);
                    if (!NT_SUCCESS(Status)) {
                        __leave;
                    }

                    /* a mapped page written now would zero the data before it */
                    ExAcquireResourceExclusiveLite(&Fcb->PagingIoResource, TRUE);
                    PagingIoResourceAcquired = TRUE;

                    if (ByteOffset.QuadPart > Fcb->Header.ValidDataLength.QuadPart) {
                        Status = Ext2ZeroDiskRange(IrpContext, Vcb, Fcb->Mcb,
                                        Fcb->Header.ValidDataLength.QuadPart,
                                        ByteOffset.QuadPart, TRUE);
                        Ext2VerifyAndRetry(IrpContext, Vcb, Status);
                        if (!NT_SUCCESS(Status)) {
                            __leave;
                        }
                    }

                    Status = Ext2ZeroNewBlocks(IrpContext, Vcb, Fcb->Mcb,
                                               ByteOffset.QuadPart, Length);
                    Ext2VerifyAndRetry(IrpContext, Vcb, Status);
                    if (!NT_SUCCESS(Status)) {
                        __leave;
                    }
                }
            }

            Status = Ext2LockUserBuffer(
                         IrpContext->Irp,
                         Length,
                         IoReadAccess );

            if (!NT_SUCCESS(Status)) {
                __leave;
            }

            /* CcZeroData writes from a sector, not from a block. If the block was
               never written, only its end would be zero, and its start would
               become valid with the old data of the disk. */
            if (PagingIo && !IsDirectory(Fcb)) {
                Status = Ext2ZeroNewBlocks(IrpContext, Vcb, Fcb->Mcb,
                                           ByteOffset.QuadPart, ReturnedLength);
                if (!NT_SUCCESS(Status)) {
                    __leave;
                }
            }

            Irp->IoStatus.Status = STATUS_SUCCESS;
            Irp->IoStatus.Information = ReturnedLength;

            Status = Ext2WriteInode(
                         IrpContext,
                         Vcb,
                         Fcb->Mcb,
                         (ULONGLONG)(ByteOffset.QuadPart),
                         NULL,
                         ReturnedLength,
                         TRUE,
                         &Length
                     );

            Irp = IrpContext->Irp;

            Ext2VerifyAndRetry(IrpContext, Vcb, Status);

            if (NT_SUCCESS(Status) && !CacheWriter) {

                if (ByteOffset.QuadPart + Length > Fcb->Header.ValidDataLength.QuadPart ) {

                    FileSizesChanged = TRUE;

                    if (Fcb->Header.FileSize.QuadPart < ByteOffset.QuadPart + Length) {
                        if (!PagingIo)
                            Fcb->Header.FileSize.QuadPart = ByteOffset.QuadPart + Length;
                        Fcb->Header.ValidDataLength.QuadPart = Fcb->Header.FileSize.QuadPart;
                    } else {
                        if (Fcb->Header.ValidDataLength.QuadPart < ByteOffset.QuadPart + Length)
                            Fcb->Header.ValidDataLength.QuadPart = ByteOffset.QuadPart + Length;
                    }

                    if (!PagingIo && CcIsFileCached(FileObject)) {
                        CcSetFileSizes(FileObject, (PCC_FILE_SIZES)(&(Fcb->Header.AllocationSize)));
                    }

                    DEBUG(DL_IO, ("Ext2WriteFile: %wZ written FS: %I64xh FA: %I64xh BO: %I64xh LEN: %u\n",
                                  &Fcb->Mcb->ShortName, Fcb->Header.FileSize.QuadPart,
                                   Fcb->Header.AllocationSize.QuadPart, ByteOffset.QuadPart, Length));
                }
            }
        }

        if (FileSizesChanged) {
            FileObject->Flags |= FO_FILE_SIZE_CHANGED | FO_FILE_MODIFIED;
            Ext2NotifyReportChange( IrpContext,  Vcb, Fcb->Mcb,
                                    FILE_NOTIFY_CHANGE_SIZE,
                                    FILE_ACTION_MODIFIED );
        }

    } __finally {

        /*
         *  in case we got excpetions, we need revert MajorFunction
         *  back to IRP_MJ_WRITE. The reason we do this, is to tell
         *  Ext2ExpandFile to allocate unwritten extent or don't add
         *  new blocks for indirect files.
         */
        if (IrpContext->MajorFunction > IRP_MJ_MAXIMUM_FUNCTION)
            IrpContext->MajorFunction -= IRP_MJ_MAXIMUM_FUNCTION;

        /* The disk refused the data: the file must not keep its new size, it
           would show what deleted files have left in the new blocks. If the
           volume has to be verified, the request will be done again later and
           extends the file again. */
        if (Irp && MainResourceAcquired && OldFileSize >= 0 &&
            (IrpContext->ExceptionInProgress ?
             IrpContext->ExceptionCode == STATUS_VERIFY_REQUIRED :
             !NT_SUCCESS(Status) && Status != STATUS_CANT_WAIT)) {

            LARGE_INTEGER   Size;

            if (!PagingIoResourceAcquired) {
                ExAcquireResourceExclusiveLite(&Fcb->PagingIoResource, TRUE);
                PagingIoResourceAcquired = TRUE;
            }

            Fcb->Header.FileSize.QuadPart = Fcb->Inode->i_size = OldFileSize;
            if (Fcb->Header.ValidDataLength.QuadPart > OldFileSize) {
                Fcb->Header.ValidDataLength.QuadPart = OldFileSize;
            }
            Size.QuadPart = CEILING_ALIGNED(ULONGLONG, (ULONGLONG)OldFileSize,
                                            (ULONGLONG)BLOCK_SIZE);
            __try {
                Ext2TruncateFile(IrpContext, Vcb, Fcb->Mcb, &Size);
                Fcb->Header.AllocationSize = Size;
                Ext2SaveInode(IrpContext, Vcb, Fcb->Inode);
                if (CcIsFileCached(FileObject)) {
                    CcSetFileSizes(FileObject, (PCC_FILE_SIZES)(&(Fcb->Header.AllocationSize)));
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                /* cleanup will free the blocks */
                SetLongFlag(Fcb->Flags, FCB_ALLOC_IN_WRITE);
            }
        }

        if (Irp) {
            if (PagingIoResourceAcquired) {
                ExReleaseResourceLite(&Fcb->PagingIoResource);
            }

            if (MainResourceAcquired) {
                ExReleaseResourceLite(&Fcb->MainResource);
            }
        }

        if (!OpPostIrp && !IrpContext->ExceptionInProgress) {

            if (Irp) {

                if (Status == STATUS_PENDING ||
                        Status == STATUS_CANT_WAIT ) {

                    if (!bDeferred) {
                        Status = Ext2QueueRequest(IrpContext);
                    }

                } else {

                    if (NT_SUCCESS(Status) && !PagingIo) {

                        if (SynchronousIo) {
                            FileObject->CurrentByteOffset.QuadPart =
                                ByteOffset.QuadPart + Irp->IoStatus.Information;
                        }

                        SetFlag(FileObject->Flags, FO_FILE_MODIFIED);
                        SetLongFlag(Fcb->Flags, FCB_FILE_MODIFIED);
                        ClearLongFlag(Fcb->Flags, FCB_LOST_WRITE);

                        /* written through, but the disk has refused it */
                        if (!Nocache &&
                            IsFlagOn(FileObject->Flags, FO_WRITE_THROUGH) &&
                            Ext2IsStale(Fcb, ByteOffset.QuadPart, Length)) {
                            Status = Fcb->Refused.Status;
                        } else if (Ccb != NULL && IrpContext->IsTopLevel &&
                            IsFlagOn(Ccb->Flags, CCB_WRITE_THROUGH) &&
                            !IsFlagOn(IrpContext->MinorFunction, IRP_MN_MDL)) {
                            Status = Ext2WriteThrough(IrpContext, Vcb);
                        }
                    }

                    Status = Ext2CompleteIrpContext(IrpContext, Status);
                }
            } else {
                Ext2FreeIrpContext(IrpContext);
            }
        }
    }

    DEBUG(DL_IO, ("Ext2WriteFile: %wZ written at Offset=%I64xh Length=%xh PagingIo=%d Nocache=%d "
                  "RetLen=%xh VDL=%I64xh FileSize=%I64xh i_size=%I64xh Status=%xh\n",
                  &Fcb->Mcb->ShortName, ByteOffset, Length, PagingIo, Nocache, ReturnedLength,
                  Fcb->Header.ValidDataLength.QuadPart,Fcb->Header.FileSize.QuadPart,
                  Fcb->Inode->i_size, Status));

    return Status;
}

NTSTATUS
Ext2WriteComplete (IN PEXT2_IRP_CONTEXT IrpContext)
{
    NTSTATUS        Status = STATUS_UNSUCCESSFUL;
    PFILE_OBJECT    FileObject;
    PIRP            Irp;
    PIO_STACK_LOCATION IrpSp;
    PEXT2_FCBVCB    FcbOrVcb;
    PEXT2_CCB       Ccb;
    PMDL            Mdl;
    LONGLONG        Length = 0;

    __try {

        ASSERT(IrpContext);
        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        FileObject = IrpContext->FileObject;

        Irp = IrpContext->Irp;
        IrpSp = IoGetCurrentIrpStackLocation(Irp);

        for (Mdl = Irp->MdlAddress; Mdl != NULL; Mdl = Mdl->Next) {
            Length += MmGetMdlByteCount(Mdl);
        }

        CcMdlWriteComplete(FileObject, &(IrpSp->Parameters.Write.ByteOffset), Irp->MdlAddress);
        Irp->MdlAddress = NULL;
        Status = STATUS_SUCCESS;

        /* The file wasn't locked while its pages were filled. If the volume was
           dismounted meanwhile, they can have missed the last flush. */
        FcbOrVcb = (PEXT2_FCBVCB) FileObject->FsContext;
        if (FcbOrVcb->Identifier.Type == EXT2FCB &&
            FlagOn(((PEXT2_FCB)FcbOrVcb)->Vcb->Flags,
                   VCB_DISMOUNTING | VCB_DEVICE_REMOVED)) {
            Irp->IoStatus.Information = 0;
            Status = STATUS_TOO_LATE;
            __leave;
        }

        /* written through, but the disk has refused it */
        if (FcbOrVcb->Identifier.Type == EXT2FCB &&
            IsFlagOn(FileObject->Flags, FO_WRITE_THROUGH) &&
            Ext2IsStale((PEXT2_FCB)FcbOrVcb,
                          IrpSp->Parameters.Write.ByteOffset.QuadPart,
                          Length)) {
            Irp->IoStatus.Information = 0;
            Status = FcbOrVcb->Refused.Status;
            __leave;
        }

        Ccb = (PEXT2_CCB) FileObject->FsContext2;
        if (Ccb != NULL && IrpContext->IsTopLevel &&
            IsFlagOn(Ccb->Flags, CCB_WRITE_THROUGH)) {
            Status = Ext2WriteThrough(IrpContext,
                         (PEXT2_VCB)IrpContext->DeviceObject->DeviceExtension);
        }

    } __finally {

        if (!IrpContext->ExceptionInProgress) {
            Status = Ext2CompleteIrpContext(IrpContext, Status);
        }
    }

    return Status;
}

NTSTATUS
Ext2Write (IN PEXT2_IRP_CONTEXT IrpContext)
{
    NTSTATUS            Status;
    PEXT2_FCBVCB        FcbOrVcb;
    PDEVICE_OBJECT      DeviceObject;
    PFILE_OBJECT        FileObject;
    PEXT2_VCB           Vcb;
    BOOLEAN             bCompleteRequest = TRUE;

    ASSERT(IrpContext);

    ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
           (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

    __try {

        if (IsFlagOn(IrpContext->MinorFunction, IRP_MN_COMPLETE)) {

            Status =  Ext2WriteComplete(IrpContext);
            bCompleteRequest = FALSE;

        } else {

            DeviceObject = IrpContext->DeviceObject;
            if (IsExt2FsDevice(DeviceObject)) {
                Status = STATUS_INVALID_DEVICE_REQUEST;
                __leave;
            }
            FileObject = IrpContext->FileObject;

            Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;

            if (Vcb->Identifier.Type != EXT2VCB ||
                    Vcb->Identifier.Size != sizeof(EXT2_VCB) ) {
                Status = STATUS_INVALID_PARAMETER;
                __leave;
            }

            /*
             * A volume is mounted read-only if the journal can't be recovered
             * or if it has features that are not supported. The owner of the
             * volume lock can still write to the volume itself, otherwise it
             * would not be possible to repair or format it.
             */
            if (IsVcbReadOnly(Vcb) &&
                (IsFlagOn(Vcb->Flags, VCB_WRITE_PROTECTED) ||
                 !IsFlagOn(Vcb->Flags, VCB_VOLUME_LOCKED) ||
                 Vcb->LockFile != FileObject)) {
                Status = STATUS_MEDIA_WRITE_PROTECTED;
                __leave;
            }

            if (IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED)) {
                Status = STATUS_NO_SUCH_DEVICE;
                __leave;
            }

            /* with a journal, the cache of a locked volume can still be
               flushed, since that doesn't write to the disk */
            if (FlagOn(Vcb->Flags, VCB_VOLUME_LOCKED) &&
                Vcb->LockFile != FileObject &&
                !(IsVcbJournaling(Vcb) && FileObject == Vcb->Volume &&
                  IsFlagOn(IrpContext->Irp->Flags, IRP_PAGING_IO))) {
                Status = STATUS_ACCESS_DENIED;
                __leave;
            }

            FcbOrVcb = (PEXT2_FCBVCB) FileObject->FsContext;

            if (FcbOrVcb->Identifier.Type == EXT2VCB) {

                /* old metadata, for a disk that can be used by others */
                if (IsFlagOn(Vcb->Flags, VCB_WRITES_STOPPED) &&
                    IsFlagOn(IrpContext->Irp->Flags, IRP_PAGING_IO)) {
                    Status = STATUS_TOO_LATE;
                    __leave;
                }

                Status = Ext2WriteVolume(IrpContext);
                if (!NT_SUCCESS(Status)) {
                    DbgBreak();
                }
                bCompleteRequest = FALSE;

            } else if (FcbOrVcb->Identifier.Type == EXT2FCB) {

                if (IsFlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING)) {
                    Status = STATUS_TOO_LATE;
                    __leave;
                }

                Status = Ext2WriteFile(IrpContext);
                if (!NT_SUCCESS(Status)) {
                    DbgBreak();
                }

                bCompleteRequest = FALSE;
            } else {
                Status = STATUS_INVALID_PARAMETER;
            }
        }

    } __finally {

        /* after an exception, Ext2ExceptionHandler still needs the request */
        if (bCompleteRequest && !IrpContext->ExceptionInProgress) {
            Status = Ext2CompleteIrpContext(IrpContext, Status);
        }
    }

    return Status;
}
