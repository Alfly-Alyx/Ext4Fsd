/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             block.c
 * PROGRAMMER:       Matt Wu <mattwu@163.com>
 * HOMEPAGE:         http://www.ext2fsd.com
 * UPDATE HISTORY:
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

NTSTATUS
Ext2ReadWriteBlockSyncCompletionRoutine (
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context    );

NTSTATUS
Ext2ReadWriteBlockAsyncCompletionRoutine (
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context    );

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, Ext2LockUserBuffer)
#pragma alloc_text(PAGE, Ext2ReadSync)
#pragma alloc_text(PAGE, Ext2ReadDisk)
#pragma alloc_text(PAGE, Ext2DiskIoControl)
#pragma alloc_text(PAGE, Ext2DiskShutDown)
#endif

/* FUNCTIONS ***************************************************************/

static NTSTATUS
Ext2CheckMediaCompletion (
    IN PDEVICE_OBJECT   DeviceObject,
    IN PIRP             Irp,
    IN PVOID            Context
)
{
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);

    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Check if there is a media in the device, and get the number of media changes.
   This works while the volume is being verified or mounted. */
NTSTATUS
Ext2CheckMedia (
    IN PDEVICE_OBJECT   TargetDevice,
    OUT PULONG          ChangeCount
)
{
    PIRP            Irp;
    KEVENT          Event;
    NTSTATUS        Status = STATUS_UNSUCCESSFUL;
    PIO_STACK_LOCATION IrpSp;
    PULONG          Count;
    LARGE_INTEGER   Timeout;
    int             i;

    *ChangeCount = 0;

    Count = Ext2AllocatePool(NonPagedPool, sizeof(ULONG), 'EK2E');
    if (Count == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* the first request after a change can fail only to report it */
    for (i = 0; i < 3; i++) {

        /* This can be called for paging requests, where a special kernel APC
           is maybe not delivered: the event is set by a completion routine. */
        Irp = IoAllocateIrp(TargetDevice->StackSize, FALSE);
        if (Irp == NULL) {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }

        KeInitializeEvent(&Event, NotificationEvent, FALSE);
        *Count = 0;

        Irp->AssociatedIrp.SystemBuffer = Count;
        Irp->Tail.Overlay.Thread = PsGetCurrentThread();
        Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;

        IrpSp = IoGetNextIrpStackLocation(Irp);
        IrpSp->MajorFunction = IRP_MJ_DEVICE_CONTROL;
        IrpSp->Parameters.DeviceIoControl.IoControlCode = IOCTL_DISK_CHECK_VERIFY;
        IrpSp->Parameters.DeviceIoControl.OutputBufferLength = sizeof(ULONG);
        SetFlag(IrpSp->Flags, SL_OVERRIDE_VERIFY_VOLUME);

        IoSetCompletionRoutine(Irp, Ext2CheckMediaCompletion, &Event,
                               TRUE, TRUE, TRUE);
        IoCallDriver(TargetDevice, Irp);

        Timeout.QuadPart = (LONGLONG)-30 * 10 * 1000 * 1000; /* 30 seconds */
        if (KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE,
                                  &Timeout) == STATUS_TIMEOUT) {
            IoCancelIrp(Irp);
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = STATUS_IO_TIMEOUT;
        } else {
            Status = Irp->IoStatus.Status;
        }
        IoFreeIrp(Irp);

        if (Status != STATUS_VERIFY_REQUIRED) {
            break;
        }
    }

    if (NT_SUCCESS(Status)) {
        *ChangeCount = *Count;
    }
    Ext2FreePool(Count, 'EK2E');

    return Status;
}

/* A request was refused because the device was reset. Returns TRUE if the media
   was never taken out since the volume was mounted: the request can be done again
   without waiting until the volume is verified. The criterion is the same as in
   Ext2VerifyVolume, but this function can be called with any lock held. */

BOOLEAN
Ext2IsSameMedia (IN PEXT2_VCB Vcb)
{
    ULONG   ChangeCount = 0;

    if (IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED) || !IsMounted(Vcb) ||
        !NT_SUCCESS(Ext2CheckMedia(Vcb->TargetDeviceObject, &ChangeCount)) ||
        ChangeCount != Vcb->ChangeCount) {
        return FALSE;
    }

    /* the disk driver asked this thread to verify the volume */
    IoSetDeviceToVerify(PsGetCurrentThread(), NULL);

    return TRUE;
}

/* Mark the volume to be verified, or remove the mark. The device can already
   belong to another Vcb, when its media was changed. */
VOID
Ext2MarkVerify (
    IN PEXT2_VCB    Vcb,
    IN BOOLEAN      bVerify
)
{
    PDEVICE_OBJECT  RealDevice = Vcb->Vpb->RealDevice;
    KIRQL           Irql;

    IoAcquireVpbSpinLock(&Irql);
    if (Vcb->Vpb == RealDevice->Vpb) {
        if (bVerify) {
            SetFlag(RealDevice->Flags, DO_VERIFY_VOLUME);
        } else {
            ClearFlag(RealDevice->Flags, DO_VERIFY_VOLUME);
        }
    }
    IoReleaseVpbSpinLock(Irql);
}

/* Was the media changed without any refused request? It's possible for example
   if another volume of the same disk was verified since. An error doesn't mean
   a change, and the next request will get it too. With bRecently, the device
   isn't asked more than every 200 ms. */
BOOLEAN
Ext2IsNewMedia (
    IN PEXT2_VCB    Vcb,
    IN BOOLEAN      bRecently
)
{
    ULONGLONG   Now = KeQueryInterruptTime();
    ULONG       ChangeCount = 0;

    if (!IsFlagOn(Vcb->Flags, VCB_REMOVABLE_MEDIA) ||
        IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED) || !IsMounted(Vcb) ||
        (bRecently && Now - Vcb->MediaChecked < 200 * 10 * 1000)) {
        return FALSE;
    }

    if (NT_SUCCESS(Ext2CheckMedia(Vcb->TargetDeviceObject, &ChangeCount)) &&
        ChangeCount != Vcb->ChangeCount) {
        Ext2MarkVerify(Vcb, TRUE);
        return TRUE;
    }

    Vcb->MediaChecked = Now;

    return FALSE;
}

/* The same as Ext2IsSameMedia for a write or a flush that will be done again. The disk driver would
   not refuse it if the media is changed just now and the request had the flag
   SL_OVERRIDE_VERIFY_VOLUME, and it would go to the new media. So the volume is
   marked as verified instead: a change that this function doesn't see marks it
   again, and the request is refused. */
BOOLEAN
Ext2VerifySameMedia (IN PEXT2_VCB Vcb)
{
    /* After a failed commit, the volume has to be mounted again. The mark must
       stay until then. */
    if (IsFlagOn(Vcb->Flags, VCB_READ_ONLY) || !Ext2IsSameMedia(Vcb)) {
        return FALSE;
    }

    Ext2MarkVerify(Vcb, FALSE);

    /* was it changed before the mark was cleared? */
    if (!Ext2IsSameMedia(Vcb)) {
        Ext2MarkVerify(Vcb, TRUE);
        return FALSE;
    }

    return TRUE;
}

PMDL
Ext2CreateMdl (
    IN PVOID Buffer,
    IN ULONG Length,
    IN LOCK_OPERATION op
)
{
    NTSTATUS Status;
    PMDL Mdl = NULL;

    ASSERT (Buffer != NULL);
    Mdl = IoAllocateMdl (Buffer, Length, FALSE, FALSE, NULL);
    if (Mdl == NULL) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    } else {
        __try {
            if (MmIsNonPagedSystemAddressValid(Buffer)) {
                MmBuildMdlForNonPagedPool(Mdl);
            } else {
                MmProbeAndLockPages(Mdl, KernelMode, op);
            }
            Status = STATUS_SUCCESS;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            IoFreeMdl (Mdl);
            Mdl = NULL;
            DbgBreak();
            Status = STATUS_INVALID_USER_BUFFER;
        }
    }
    return Mdl;
}

VOID
Ext2DestroyMdl (IN PMDL Mdl)
{
    ASSERT (Mdl != NULL);
    while (Mdl) {
        PMDL Next;
        Next = Mdl->Next;
        Mdl->Next = NULL;
        if (IsFlagOn(Mdl->MdlFlags, MDL_PAGES_LOCKED)) {
            MmUnlockPages (Mdl);
        }
        IoFreeMdl (Mdl);
        Mdl = Next;
    }
}

NTSTATUS
Ext2LockUserBuffer (IN PIRP     Irp,
                    IN ULONG            Length,
                    IN LOCK_OPERATION   Operation)
{
    NTSTATUS Status;
    ASSERT(Irp != NULL);

    if (Irp->MdlAddress != NULL) {
        return STATUS_SUCCESS;
    }

    IoAllocateMdl(Irp->UserBuffer, Length, FALSE, FALSE, Irp);
    if (Irp->MdlAddress == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    __try {

        MmProbeAndLockPages(Irp->MdlAddress, Irp->RequestorMode, Operation);
        Status = STATUS_SUCCESS;

    } __except (EXCEPTION_EXECUTE_HANDLER) {

        DbgBreak();
        IoFreeMdl(Irp->MdlAddress);
        Irp->MdlAddress = NULL;
        Status = STATUS_INVALID_USER_BUFFER;
    }

    return Status;
}

PVOID
Ext2GetUserBuffer (IN PIRP Irp )
{
    ASSERT(Irp != NULL);

    if (Irp->MdlAddress) {

#if (_WIN32_WINNT >= 0x0500)
        return MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
#else
        return MmGetSystemAddressForMdl(Irp->MdlAddress);
#endif
    } else {

        return Irp->UserBuffer;
    }
}

NTSTATUS
Ext2ReadWriteBlockSyncCompletionRoutine (
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context    )
{
    PEXT2_RW_CONTEXT pContext = (PEXT2_RW_CONTEXT)Context;

    if (Irp != pContext->MasterIrp) {

        if (!NT_SUCCESS(Irp->IoStatus.Status)) {
            pContext->MasterIrp->IoStatus = Irp->IoStatus;
        }

        IoFreeMdl(Irp->MdlAddress);
        IoFreeIrp(Irp );
    }

    if (InterlockedDecrement(&pContext->Blocks) == 0) {

        pContext->MasterIrp->IoStatus.Information = 0;
        if (NT_SUCCESS(pContext->MasterIrp->IoStatus.Status)) {

            pContext->MasterIrp->IoStatus.Information =
                pContext->Length;
        }

        KeSetEvent(&pContext->Event, 0, FALSE);
    }

    return STATUS_MORE_PROCESSING_REQUIRED;
}

NTSTATUS
Ext2ReadWriteBlockAsyncCompletionRoutine (
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context
)
{
    PEXT2_RW_CONTEXT pContext = (PEXT2_RW_CONTEXT)Context;
    PIO_STACK_LOCATION iosp;

    ASSERT(FALSE == pContext->Wait);

    if (Irp != pContext->MasterIrp && !NT_SUCCESS(Irp->IoStatus.Status)) {
        pContext->MasterIrp->IoStatus = Irp->IoStatus;
    }

    if (InterlockedDecrement(&pContext->Blocks) == 0) {

        if (NT_SUCCESS(pContext->MasterIrp->IoStatus.Status)) {

            /* set written bytes to status information */
            pContext->MasterIrp->IoStatus.Information = pContext->Length;

            if (pContext->FileObject != NULL && !IsFlagOn(pContext->MasterIrp->Flags, IRP_PAGING_IO)) {

                /* modify FileObject flags, skip this for volume direct access */
                SetFlag( pContext->FileObject->Flags,
                         IsFlagOn(pContext->Flags, EXT2_RW_CONTEXT_WRITE) ?
                         FO_FILE_MODIFIED : FO_FILE_FAST_IO_READ);

                /* update Current Byteoffset */
                if (IsFlagOn(pContext->FileObject->Flags, FO_SYNCHRONOUS_IO)) {
                    iosp = IoGetCurrentIrpStackLocation(pContext->MasterIrp);
                    pContext->FileObject->CurrentByteOffset.QuadPart =
                        iosp->Parameters.Read.ByteOffset.QuadPart +  pContext->Length;
                }
            }

        } else {

            pContext->MasterIrp->IoStatus.Information = 0;
            pContext->MasterIrp->IoStatus.Status = Ext2PagingWriteStatus(
                pContext->MasterIrp, IsFlagOn(pContext->Flags, EXT2_RW_CONTEXT_WRITE),
                pContext->MasterIrp->IoStatus.Status);
        }

        if (pContext->Vcb) {
            Ext2JournalDataEnd(pContext->Vcb);
        }

        Ext2NoteWrite(pContext->MasterIrp, pContext->MasterIrp->IoStatus.Status);

        /* release the locked resource acquired by the caller */
        if (pContext->Resource) {
            ExReleaseResourceForThread(pContext->Resource, pContext->ThreadId);
        }

        Ext2FreePool(pContext, EXT2_RWC_MAGIC);
        DEC_MEM_COUNT(PS_RW_CONTEXT, pContext, sizeof(EXT2_RW_CONTEXT));
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Ext2SubmitBlocks(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_EXTENT         Chain,
    IN ULONG                Length
    )
{
    PIRP                Irp;
    PIRP                MasterIrp = IrpContext->Irp;
    PIO_STACK_LOCATION  IrpSp;
    PMDL                Mdl;
    PEXT2_RW_CONTEXT    pContext = NULL;
    PEXT2_EXTENT        Extent;
    KEVENT              Wait;
    NTSTATUS            Status = STATUS_SUCCESS;
    BOOLEAN             bMasterCompleted = FALSE;
    BOOLEAN             bBugCheck = FALSE;
    ULONGLONG           Start = 0;

    ASSERT(MasterIrp);

    __try {

        pContext = Ext2AllocatePool(NonPagedPool, sizeof(EXT2_RW_CONTEXT), EXT2_RWC_MAGIC);

        if (!pContext) {
            DEBUG(DL_ERR, ( "Ex2ReadWriteBlocks: failed to allocate pContext.\n"));
            Status = STATUS_INSUFFICIENT_RESOURCES;
            __leave;
        }

        INC_MEM_COUNT(PS_RW_CONTEXT, pContext, sizeof(EXT2_RW_CONTEXT));
        RtlZeroMemory(pContext, sizeof(EXT2_RW_CONTEXT));
        pContext->Wait = Ext2CanIWait();
        pContext->MasterIrp = MasterIrp;
        pContext->Length = Length;

        if (IrpContext->MajorFunction == IRP_MJ_WRITE) {
            SetFlag(pContext->Flags, EXT2_RW_CONTEXT_WRITE);
        }

        if (pContext->Wait) {

            KeInitializeEvent(&(pContext->Event), NotificationEvent, FALSE);

        } else if (IrpContext->Fcb->Identifier.Type == EXT2FCB) {

            if (IsFlagOn(MasterIrp->Flags, IRP_PAGING_IO)) {
                pContext->Resource = &IrpContext->Fcb->PagingIoResource;
            } else {
                pContext->Resource = &IrpContext->Fcb->MainResource;
            }

            pContext->FileObject = IrpContext->FileObject;
            pContext->ThreadId = ExGetCurrentResourceThread();
        }


        if (NULL == Chain->Next && 0 == Chain->Offset) {

            /* we get only 1 extent to dispatch, then don't bother allocating new irps */

            /* setup the Stack location to do a read from the disk driver. */
            IrpSp = IoGetNextIrpStackLocation(MasterIrp);
            IrpSp->MajorFunction = IrpContext->MajorFunction;
            IrpSp->Parameters.Read.Length = Chain->Length;
            IrpSp->Parameters.Read.ByteOffset.QuadPart = Chain->Lba;
            if (IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH)) {
                SetFlag(IrpSp->Flags, SL_WRITE_THROUGH);
            }
            if (IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_VERIFY_READ)) {
                SetFlag(IrpSp->Flags, SL_OVERRIDE_VERIFY_VOLUME);
            }

            IoSetCompletionRoutine(
                    MasterIrp,
                    Ext2CanIWait() ?
                    Ext2ReadWriteBlockSyncCompletionRoutine :
                    Ext2ReadWriteBlockAsyncCompletionRoutine,
                    (PVOID) pContext,
                    TRUE,
                    TRUE,
                    TRUE );

            /* intialize context block */
            Chain->Irp = MasterIrp;
            pContext->Blocks = 1;

        } else {

            for (Extent = Chain; Extent != NULL; Extent = Extent->Next) {

                do {
                    Irp = IoMakeAssociatedIrp(
                              MasterIrp,
                              (CCHAR)(Vcb->TargetDeviceObject->StackSize + 1) );
                } while (!Irp && Ext2WaitForMemory(&Start));

                if (!Irp) {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    __leave;
                }
                Extent->Irp = Irp;

                do {
                    Mdl = IoAllocateMdl( (PCHAR)MasterIrp->UserBuffer +
                                         Extent->Offset,
                                         Extent->Length,
                                         FALSE,
                                         FALSE,
                                         Irp );
                } while (!Mdl && Ext2WaitForMemory(&Start));

                if (!Mdl)  {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    __leave;
                }

                IoBuildPartialMdl( MasterIrp->MdlAddress,
                                   Mdl,
                                   (PCHAR)MasterIrp->UserBuffer+Extent->Offset,
                                   Extent->Length );

                IoSetNextIrpStackLocation(Irp);
                IrpSp = IoGetCurrentIrpStackLocation(Irp);

                IrpSp->MajorFunction = IrpContext->MajorFunction;
                IrpSp->Parameters.Read.Length = Extent->Length;
                IrpSp->Parameters.Read.ByteOffset.QuadPart = Extent->Lba;

                IoSetCompletionRoutine(
                    Irp,
                    Ext2CanIWait() ?
                    Ext2ReadWriteBlockSyncCompletionRoutine :
                    Ext2ReadWriteBlockAsyncCompletionRoutine,
                    (PVOID) pContext,
                    TRUE,
                    TRUE,
                    TRUE );

                IrpSp = IoGetNextIrpStackLocation(Irp);

                IrpSp->MajorFunction = IrpContext->MajorFunction;
                IrpSp->Parameters.Read.Length =Extent->Length;
                IrpSp->Parameters.Read.ByteOffset.QuadPart = Extent->Lba;

                /* set write through flag */
                if (IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WRITE_THROUGH)) {
                    SetFlag( IrpSp->Flags, SL_WRITE_THROUGH );
                }

                /* set verify flag */
                if (IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_VERIFY_READ)) {
                    SetFlag(IrpSp->Flags, SL_OVERRIDE_VERIFY_VOLUME);
                }

                pContext->Blocks += 1;
            }

            MasterIrp->AssociatedIrp.IrpCount = pContext->Blocks;
            if (Ext2CanIWait()) {
                MasterIrp->AssociatedIrp.IrpCount += 1;
            }
        }
        if (!Ext2CanIWait()) {
            /* mark MasterIrp pending */
            IoMarkIrpPending(pContext->MasterIrp);
        }

        /* the metadata of this data can't be committed before it's written */
        if (!pContext->Wait && IrpContext->MajorFunction == IRP_MJ_WRITE &&
            IrpContext->Fcb->Identifier.Type == EXT2FCB &&
            IsVcbJournaling(Vcb)) {
            pContext->Vcb = Vcb;
            Ext2JournalDataStart(Vcb);
        }

        bBugCheck = TRUE;

        for (Extent = Chain; Extent != NULL; Extent = Extent->Next) {
            Status = IoCallDriver ( Vcb->TargetDeviceObject,
                                    Extent->Irp);
            Extent->Irp = NULL;
        }

        if (Ext2CanIWait()) {
            LARGE_INTEGER Timeout;
            Timeout.QuadPart = (LONGLONG)-30 * 10 * 1000 * 1000; /* 30 seconds */
            Status = KeWaitForSingleObject( &(pContext->Event),
                                   Executive, KernelMode, FALSE, &Timeout );
            if (Status == STATUS_TIMEOUT) {
                /* The disk driver still uses pContext, the irps and the
                   buffer: they can't be released before it is done. The
                   associated irps free themselves at completion, so only
                   MasterIrp can be cancelled safely. */
                if (NULL == Chain->Next && 0 == Chain->Offset) {
                    IoCancelIrp(MasterIrp);
                }
                KeWaitForSingleObject( &(pContext->Event),
                                       Executive, KernelMode, FALSE, NULL );
            }
            KeClearEvent( &(pContext->Event) );
        } else {
            bMasterCompleted = TRUE;
        }

    } __finally {

        for (Extent = Chain; Extent != NULL; Extent = Extent->Next)  {
            if (Extent->Irp != NULL ) {
                if (Extent->Irp->MdlAddress != NULL) {
                    IoFreeMdl(Extent->Irp->MdlAddress );
                }
                IoFreeIrp(Extent->Irp);
            }
        }

        if (IrpContext->ExceptionInProgress) {

            if (bBugCheck) {
                Ext2BugCheck(EXT2_BUGCHK_BLOCK, 0, 0, 0);
            }

        } else if (!bBugCheck) {

            /* Nothing was sent to the disk. Status is the error: the one of
               MasterIrp is still a success. */
            if (pContext) {
                Ext2FreePool(pContext, EXT2_RWC_MAGIC);
                DEC_MEM_COUNT(PS_RW_CONTEXT, pContext, sizeof(EXT2_RW_CONTEXT));
            }

        } else {

            if (Ext2CanIWait()) {
                if (MasterIrp) {
                    Status = MasterIrp->IoStatus.Status;
                }
                if (pContext) {
                    Ext2FreePool(pContext, EXT2_RWC_MAGIC);
                    DEC_MEM_COUNT(PS_RW_CONTEXT, pContext, sizeof(EXT2_RW_CONTEXT));
                }
            } else {
                if (bMasterCompleted) {
                    IrpContext->Irp = NULL;
                    Status = STATUS_PENDING;
                }
            }
        }
    }

    return Status;
}

NTSTATUS
Ext2ReadWriteBlocks(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_EXTENT         Chain,
    IN ULONG                Length
    )
{
    NTSTATUS    Status;

    if (IrpContext->MajorFunction != IRP_MJ_READ && Ext2CanIWait() &&
        Ext2IsNewMedia(Vcb, TRUE)) {
        return STATUS_VERIFY_REQUIRED;
    }

    Status = Ext2SubmitBlocks(IrpContext, Vcb, Chain, Length);

    /* The irp was not completed if we could wait. As NTFS, don't fail because the
       device was only reset. */
    if (Status == STATUS_VERIFY_REQUIRED && Ext2CanIWait() &&
        !IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_VERIFY_READ)) {

        if (IrpContext->MajorFunction != IRP_MJ_READ) {

            if (Ext2VerifySameMedia(Vcb)) {
                IrpContext->Irp->IoStatus.Status = STATUS_SUCCESS;
                Status = Ext2SubmitBlocks(IrpContext, Vcb, Chain, Length);
            }

        } else if (Ext2IsSameMedia(Vcb)) {

            IrpContext->Irp->IoStatus.Status = STATUS_SUCCESS;
            SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_VERIFY_READ);
            Status = Ext2SubmitBlocks(IrpContext, Vcb, Chain, Length);
            ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_VERIFY_READ);
        }
    }

    return Status;
}

NTSTATUS
Ext2ReadSync(
    IN PEXT2_VCB        Vcb,
    IN ULONGLONG        Offset,
    IN ULONG            Length,
    OUT PVOID           Buffer,
    IN BOOLEAN          bVerify
)
{
    PKEVENT         Event = NULL;

    PIRP            Irp;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS        Status = STATUS_INSUFFICIENT_RESOURCES;


    ASSERT(Vcb != NULL);
    ASSERT(Vcb->TargetDeviceObject != NULL);
    ASSERT(Buffer != NULL);

    __try {

        Event = Ext2AllocatePool(NonPagedPool, sizeof(KEVENT), 'EK2E');

        if (NULL == Event) {
            DEBUG(DL_ERR, ( "Ex2ReadSync: failed to allocate Event.\n"));
            __leave;
        }

        INC_MEM_COUNT(PS_DISK_EVENT, Event, sizeof(KEVENT));

        KeInitializeEvent(Event, NotificationEvent, FALSE);

        Irp = IoBuildSynchronousFsdRequest(
                  IRP_MJ_READ,
                  Vcb->TargetDeviceObject,
                  Buffer,
                  Length,
                  (PLARGE_INTEGER)(&Offset),
                  Event,
                  &IoStatus
              );

        if (!Irp) {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            __leave;
        }

        /* without this flag the read fails while the volume is verified */
        if (bVerify) {
            SetFlag(IoGetNextIrpStackLocation(Irp)->Flags, SL_OVERRIDE_VERIFY_VOLUME);
        }

        Status = IoCallDriver(Vcb->TargetDeviceObject, Irp);

        if (Status == STATUS_PENDING) {
            LARGE_INTEGER Timeout;
            Timeout.QuadPart = (LONGLONG)-30 * 10 * 1000 * 1000; /* 30 seconds */
            Status = KeWaitForSingleObject(
                Event,
                Suspended,
                KernelMode,
                FALSE,
                &Timeout
            );

            if (Status == STATUS_TIMEOUT) {
                IoCancelIrp(Irp);
                KeWaitForSingleObject(Event, Executive, KernelMode, FALSE, NULL);
                Status = STATUS_IO_TIMEOUT;
            } else {
                Status = IoStatus.Status;
            }
        }

    } __finally {

        if (Event) {
            Ext2FreePool(Event, 'EK2E');
            DEC_MEM_COUNT(PS_DISK_EVENT, Event, sizeof(KEVENT));
        }
    }

    /* the device was only reset */
    if (Status == STATUS_VERIFY_REQUIRED && !bVerify && Ext2IsSameMedia(Vcb)) {
        Status = Ext2ReadSync(Vcb, Offset, Length, Buffer, TRUE);
    }

    return Status;
}

/* Write to the disk without the cache. Buffer must be non paged. */
NTSTATUS
Ext2WriteSync(
    IN PEXT2_VCB        Vcb,
    IN ULONGLONG        Offset,
    IN ULONG            Length,
    IN PVOID            Buffer
)
{
    PIRP            Irp;
    BOOLEAN         Again = FALSE;
    KEVENT          Event;
    IO_STATUS_BLOCK IoStatus;
    LARGE_INTEGER   ByteOffset;
    NTSTATUS        Status;

    ASSERT(Vcb->TargetDeviceObject != NULL);
    ASSERT((Offset & (SECTOR_SIZE - 1)) == 0);
    ASSERT((Length & (SECTOR_SIZE - 1)) == 0);

again:

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    ByteOffset.QuadPart = (LONGLONG)Offset;

    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_WRITE,
                                       Vcb->TargetDeviceObject,
                                       Buffer,
                                       Length,
                                       &ByteOffset,
                                       &Event,
                                       &IoStatus);
    if (!Irp) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = IoCallDriver(Vcb->TargetDeviceObject, Irp);
    if (Status == STATUS_PENDING) {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    /* A commit must not fail because the device was only reset */
    if (Status == STATUS_VERIFY_REQUIRED && !Again && Ext2VerifySameMedia(Vcb)) {
        Again = TRUE;
        goto again;
    }

    return Status;
}

/* Make sure that the device wrote everything it was given */
NTSTATUS
Ext2FlushDisk(IN PEXT2_VCB Vcb)
{
    PIRP            Irp;
    BOOLEAN         Again = FALSE;
    KEVENT          Event;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS        Status;

again:

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_FLUSH_BUFFERS,
                                       Vcb->TargetDeviceObject,
                                       NULL,
                                       0,
                                       NULL,
                                       &Event,
                                       &IoStatus);
    if (!Irp) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = IoCallDriver(Vcb->TargetDeviceObject, Irp);
    if (Status == STATUS_PENDING) {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    if (Status == STATUS_VERIFY_REQUIRED && !Again && Ext2VerifySameMedia(Vcb)) {
        Again = TRUE;
        goto again;
    }

    /* the device has no cache to flush */
    if (Status == STATUS_INVALID_DEVICE_REQUEST ||
        Status == STATUS_NOT_SUPPORTED ||
        Status == STATUS_NOT_IMPLEMENTED) {
        Status = STATUS_SUCCESS;
    }

    /* The next flush could succeed although the device lost what was in its
       cache */
    if (!NT_SUCCESS(Status) && !IsMemoryMissing(Status)) {
        InterlockedExchange(&Vcb->Journal.WriteFailed, TRUE);
    }

    return Status;
}

NTSTATUS
Ext2ReadDisk(
    IN PEXT2_VCB   Vcb,
    IN ULONGLONG   Offset,
    IN ULONG       Size,
    IN PVOID       Buffer,
    IN BOOLEAN     bVerify )
{
    NTSTATUS    Status;
    PUCHAR      Buf;
    ULONG       Length;
    ULONGLONG   Lba;

    Lba = Offset & (~((ULONGLONG)SECTOR_SIZE - 1));
    Length = (ULONG)(Size + Offset + SECTOR_SIZE - 1 - Lba) &
             (~((ULONG)SECTOR_SIZE - 1));

    Buf = Ext2AllocatePool(PagedPool, Length, EXT2_DATA_MAGIC);
    if (!Buf) {
        DEBUG(DL_ERR, ( "Ext2ReadDisk: failed to allocate Buffer.\n"));
        Status = STATUS_INSUFFICIENT_RESOURCES;

        goto errorout;
    }
    INC_MEM_COUNT(PS_DISK_BUFFER, Buf, Length);

    Status = Ext2ReadSync(  Vcb,
                            Lba,
                            Length,
                            Buf,
                            bVerify );

    if (!NT_SUCCESS(Status)) {
        DEBUG(DL_ERR, ("Ext2ReadDisk: disk i/o error: %xh.\n", Status));
        goto errorout;
    }

    RtlCopyMemory(Buffer, &Buf[Offset - Lba], Size);

errorout:

    if (Buf) {
        Ext2FreePool(Buf, EXT2_DATA_MAGIC);
        DEC_MEM_COUNT(PS_DISK_BUFFER, Buf, Length);
    }

    return Status;
}

NTSTATUS
Ext2DiskIoControl (
    IN PDEVICE_OBJECT   DeviceObject,
    IN ULONG            IoctlCode,
    IN PVOID            InputBuffer,
    IN ULONG            InputBufferSize,
    IN OUT PVOID        OutputBuffer,
    IN OUT PULONG       OutputBufferSize)
{
    ULONG           OutBufferSize = 0;
    KEVENT          Event;
    PIRP            Irp;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS        Status;

    ASSERT(DeviceObject != NULL);

    if (OutputBufferSize)
    {
        OutBufferSize = *OutputBufferSize;
    }

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Irp = IoBuildDeviceIoControlRequest(
              IoctlCode,
              DeviceObject,
              InputBuffer,
              InputBufferSize,
              OutputBuffer,
              OutBufferSize,
              FALSE,
              &Event,
              &IoStatus
          );

    if (Irp == NULL) {
        DEBUG(DL_ERR, ( "Ext2DiskIoControl: failed to build Irp!\n"));
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = IoCallDriver(DeviceObject, Irp);

    if (Status == STATUS_PENDING)  {
        LARGE_INTEGER Timeout;
        Timeout.QuadPart = (LONGLONG)-30 * 10 * 1000 * 1000; /* 30 seconds */
        Status = KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, &Timeout);
        if (Status == STATUS_TIMEOUT) {
            IoCancelIrp(Irp);
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = STATUS_IO_TIMEOUT;
        } else {
            Status = IoStatus.Status;
        }
    }

    if (OutputBufferSize) {
        *OutputBufferSize = (ULONG)(IoStatus.Information);
    }

    return Status;
}

NTSTATUS
Ext2DiskShutDown(PEXT2_VCB Vcb)
{
    PIRP                Irp;
    KEVENT              Event;

    NTSTATUS            Status;
    IO_STATUS_BLOCK     IoStatus;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_SHUTDOWN,
                                       Vcb->TargetDeviceObject,
                                       NULL,
                                       0,
                                       NULL,
                                       &Event,
                                       &IoStatus);

    if (Irp) {
        Status = IoCallDriver(Vcb->TargetDeviceObject, Irp);

        if (Status == STATUS_PENDING) {
            LARGE_INTEGER Timeout;
            Timeout.QuadPart = (LONGLONG)-30 * 10 * 1000 * 1000; /* 30 seconds */
            Status = KeWaitForSingleObject(&Event,
                                  Executive,
                                  KernelMode,
                                  FALSE,
                                  &Timeout);

            if (Status == STATUS_TIMEOUT) {
                IoCancelIrp(Irp);
                KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
                Status = STATUS_IO_TIMEOUT;
            } else {
                Status = IoStatus.Status;
            }
        }
    } else  {
        Status = IoStatus.Status;
    }

    return Status;
}
