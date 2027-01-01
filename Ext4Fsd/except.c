/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             except.c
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
Ext2ExceptionFilter (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXCEPTION_POINTERS  ExceptionPointer
)
{
    NTSTATUS Status = EXCEPTION_EXECUTE_HANDLER;
    NTSTATUS ExceptionCode;
    PEXCEPTION_RECORD ExceptRecord;

    ExceptRecord = ExceptionPointer->ExceptionRecord;
    ExceptionCode = ExceptRecord->ExceptionCode;

    DbgPrint("-------------------------------------------------------------\n");
    DbgPrint("Exception happends in Ext2Fsd (code %xh):\n", ExceptionCode);
    DbgPrint(".exr %p;.cxr %p;\n", ExceptionPointer->ExceptionRecord,
             ExceptionPointer->ContextRecord);
    DbgPrint("-------------------------------------------------------------\n");

    DbgBreak();

    //
    // Check IrpContext is valid or not
    //

    if (IrpContext) {
        if ((IrpContext->Identifier.Type != EXT2ICX) ||
            (IrpContext->Identifier.Size != sizeof(EXT2_IRP_CONTEXT))) {
            DbgBreak();
            IrpContext = NULL;
        } else if (IrpContext->DeviceObject) {
            PEXT2_VCB Vcb = NULL;
            Vcb = (PEXT2_VCB) IrpContext->DeviceObject->DeviceExtension;
            if (NULL == Vcb) {
                Status = EXCEPTION_EXECUTE_HANDLER;
            } else {
                if (Vcb->Identifier.Type == EXT2VCB && !IsMounted(Vcb)) {
                    Status = EXCEPTION_EXECUTE_HANDLER;
                }
            }
        }
    } else {
        if (FsRtlIsNtstatusExpected(ExceptionCode)) {
            return EXCEPTION_EXECUTE_HANDLER;
        } else {
            Ext2BugCheck( EXT2_BUGCHK_EXCEPT, (ULONG_PTR)ExceptRecord,
                          (ULONG_PTR)ExceptionPointer->ContextRecord,
                          (ULONG_PTR)ExceptRecord->ExceptionAddress );
        }
    }

    if (IrpContext) {
        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);
    }

    if ( Status == EXCEPTION_EXECUTE_HANDLER ||
         FsRtlIsNtstatusExpected(ExceptionCode)) {
        //
        // If the exception is expected execute our handler
        //

        DEBUG(DL_ERR, ( "Ext2ExceptionFilter: Catching exception %xh\n",
                         ExceptionCode));

        Status = EXCEPTION_EXECUTE_HANDLER;

        if (IrpContext) {
            IrpContext->ExceptionInProgress = TRUE;
            IrpContext->ExceptionCode = ExceptionCode;
        }

    } else  {

        //
        // Continue search for an higher level exception handler
        //

        DEBUG(DL_ERR, ( "Ext2ExceptionFilter: Passing on exception %#x\n",
                        ExceptionCode));

        Status = EXCEPTION_CONTINUE_SEARCH;

        if (IrpContext) {
            Ext2FreeIrpContext(IrpContext);
        }
    }

    return Status;
}


/*
 *  Ext2VerifyAndRetry
 *
 *    A noncached request of a program failed with Status. If it's because the
 *    device was reset, raise an exception: Ext2ExceptionHandler has the volume
 *    verified and does the request again, as for the other requests.
 */

VOID
Ext2VerifyAndRetry (
    IN PEXT2_IRP_CONTEXT IrpContext,
    IN PEXT2_VCB         Vcb,
    IN NTSTATUS          Status
)
{
    if (Status == STATUS_VERIFY_REQUIRED && IrpContext->Irp &&
        !IsFlagOn(IrpContext->Irp->Flags, IRP_PAGING_IO) &&
        IrpContext->IsTopLevel && Ext2CanIWait()) {

        IoSetHardErrorOrVerifyDevice(IrpContext->Irp, Vcb->Vpb->RealDevice);
        Ext2NormalizeAndRaiseStatus(IrpContext, Status);
    }
}

NTSTATUS
Ext2ExceptionHandler (IN PEXT2_IRP_CONTEXT IrpContext)
{
    NTSTATUS Status;

    if (IrpContext) {

        if ( (IrpContext->Identifier.Type != EXT2ICX) ||
                (IrpContext->Identifier.Size != sizeof(EXT2_IRP_CONTEXT))) {
            DbgBreak();
            return STATUS_UNSUCCESSFUL;
        }

        Status = IrpContext->ExceptionCode;

        if (IrpContext->Irp) {

            //
            // Check if this error is a result of user actions
            //

            PEXT2_VCB  Vcb = NULL;
            PIRP Irp = IrpContext->Irp;
            PIO_STACK_LOCATION IrpSp;

            IrpSp = IoGetCurrentIrpStackLocation(Irp);
            Vcb = (PEXT2_VCB) IrpContext->DeviceObject->DeviceExtension;

            if (NULL == Vcb) {
                Status = STATUS_INVALID_PARAMETER;
            } else if (Vcb->Identifier.Type != EXT2VCB) {
                Status = STATUS_INVALID_PARAMETER;
            } else if (!IsMounted(Vcb)) {
                if (IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED)) {
                    Status = STATUS_NO_SUCH_DEVICE;
                } else {
                    Status = STATUS_VOLUME_DISMOUNTED;
                }
            } else if (IrpContext->MajorFunction == IRP_MJ_SET_INFORMATION &&
                       IsFlagOn(Irp->Flags, IRP_PAGING_IO) &&
                       (Status == STATUS_CANT_WAIT ||
                        Status == STATUS_VERIFY_REQUIRED)) {

                /* The memory manager makes a file longer while it creates a
                   section, and this thread has locked the file before. Another
                   thread would wait for this lock forever, and the volume can't
                   be verified with it: refuse the section. */
                Status = STATUS_FILE_LOCK_CONFLICT;

            } else {

                /* queue it again if our request is at top level */
                if (IrpContext->IsTopLevel &&
                        ((Status == STATUS_CANT_WAIT) ||
                         ((Status == STATUS_VERIFY_REQUIRED) &&
                          (KeGetCurrentIrql() >= APC_LEVEL)))) {

                    /* otherwise the request would never be completed */
                    IrpContext->ExceptionInProgress = FALSE;
                    Status = Ext2QueueRequest(IrpContext);
                }
            }

            if (Status == STATUS_PENDING) {
                goto errorout;
            }

            Status = Ext2PagingWriteStatus(
                         Irp, IrpContext->MajorFunction == IRP_MJ_WRITE, Status);

            /* The cache manager gives a program this error of a page. But no
               program has locked the file: only memory was missing. */
            if (Status == STATUS_FILE_LOCK_CONFLICT &&
                !IsFlagOn(Irp->Flags, IRP_PAGING_IO)) {
                Status = STATUS_INSUFFICIENT_RESOURCES;
            }
            Irp->IoStatus.Status = Status;

            if (IoIsErrorUserInduced(Status)) {

                //
                //  Now we will generate a pop-up to user
                //

                PDEVICE_OBJECT RealDevice;
                PVPB           Vpb = NULL;
                PETHREAD       Thread;

                if (IrpSp->FileObject != NULL) {
                    Vpb = IrpSp->FileObject->Vpb;
                }

                //
                // Get the initial thread
                //

                Thread = Irp->Tail.Overlay.Thread;
                RealDevice = IoGetDeviceToVerify( Thread );

                if (RealDevice == NULL) {
                    //
                    // Get current thread
                    //

                    Thread = PsGetCurrentThread();
                    RealDevice = IoGetDeviceToVerify( Thread );

                    ASSERT( RealDevice != NULL );
                }

                /* forget it, as fastfat does: a pointer left in the thread could
                   be used again after the device was removed and deleted */
                IoSetDeviceToVerify( Thread, NULL );

                /* The device of the file exists as long as the file. Use it, unless
                   another one has to be verified, as the disk below a logical
                   volume. */
                if (IrpContext->ExceptionCode == STATUS_VERIFY_REQUIRED &&
                    IrpSp->FileObject != NULL &&
                    IrpSp->FileObject->DeviceObject != NULL &&
                    IsFlagOn(IrpSp->FileObject->DeviceObject->Flags, DO_VERIFY_VOLUME)) {
                    RealDevice = IrpSp->FileObject->DeviceObject;
                }

                Status =  IrpContext->ExceptionCode;

                if (RealDevice != NULL) {

                    if (IrpContext->ExceptionCode == STATUS_VERIFY_REQUIRED) {

                        Status = IoVerifyVolume (RealDevice, FALSE);

                        ExAcquireResourceSharedLite(&Vcb->MainResource, TRUE);
                        if (NT_SUCCESS(Status) && (!IsMounted(Vcb) ||
                                                   IsFlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING))) {
                            Status = STATUS_WRONG_VOLUME;
                        }
                        ExReleaseResourceLite(&Vcb->MainResource);

                        if (Ext2CheckDismount(IrpContext, Vcb, FALSE)) {
                            Ext2CompleteIrpContext( IrpContext, STATUS_VOLUME_DISMOUNTED);
                            Status = STATUS_VOLUME_DISMOUNTED;
                            Irp = NULL;
                            goto errorout;
                        }

                        if ( (IrpContext->MajorFunction == IRP_MJ_CREATE) &&
                                (IrpContext->FileObject->RelatedFileObject == NULL) &&
                                ((Status == STATUS_SUCCESS) || (Status == STATUS_WRONG_VOLUME))) {

                            Irp->IoStatus.Information = IO_REMOUNT;

                            Ext2CompleteIrpContext( IrpContext, STATUS_REPARSE);
                            Status = STATUS_REPARSE;
                            Irp = NULL;
                        }

                        if (Irp) {

                            /* nothing would catch an exception raised here */
                            if (!NT_SUCCESS(Status)) {
                                Status = FsRtlNormalizeNtstatus(Status,
                                                                STATUS_UNEXPECTED_IO_ERROR);
                                Ext2CompleteIrpContext(IrpContext, Status);
                                Irp = NULL;
                                goto errorout;
                            }

                            /* otherwise the request would never be completed */
                            IrpContext->ExceptionInProgress = FALSE;
                            Status = Ext2QueueRequest(IrpContext);
                        }

                        goto errorout;

                    } else {

                        Status = STATUS_PENDING;

                        IoMarkIrpPending( Irp );
                        IoRaiseHardError( Irp, Vpb, RealDevice );
                        goto release_context;
                    }
                }
            }

            Ext2CompleteRequest(Irp, FALSE, IO_NO_INCREMENT);
        }

release_context:

        Ext2FreeIrpContext(IrpContext);

    } else {

        Status = STATUS_INVALID_PARAMETER;
    }

errorout:

    return Status;
}

