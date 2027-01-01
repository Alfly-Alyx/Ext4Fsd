/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             fsctl.c
 * PROGRAMMER:       Matt Wu <mattwu@163.com>
 * HOMEPAGE:         http://www.ext2fsd.com
 * UPDATE HISTORY:
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, Ext2IsHandleCountZero)
#pragma alloc_text(PAGE, Ext2LockVcb)
#pragma alloc_text(PAGE, Ext2LockVolume)
#pragma alloc_text(PAGE, Ext2UnlockVcb)
#pragma alloc_text(PAGE, Ext2UnlockVolume)
#pragma alloc_text(PAGE, Ext2AllowExtendedDasdIo)
#pragma alloc_text(PAGE, Ext2GetRetrievalPointerBase)
#pragma alloc_text(PAGE, Ext2QueryExtentMappings)
#pragma alloc_text(PAGE, Ext2QueryRetrievalPointers)
#pragma alloc_text(PAGE, Ext2GetRetrievalPointers)
#pragma alloc_text(PAGE, Ext2UserFsRequest)
#pragma alloc_text(PAGE, Ext2IsMediaWriteProtected)
#pragma alloc_text(PAGE, Ext2MountVolume)
#pragma alloc_text(PAGE, Ext2PurgeVolume)
#pragma alloc_text(PAGE, Ext2PurgeFile)
#pragma alloc_text(PAGE, Ext2DismountVolume)
#pragma alloc_text(PAGE, Ext2IsVolumeMounted)
#pragma alloc_text(PAGE, Ext2VerifyVolume)
#pragma alloc_text(PAGE, Ext2FileSystemControl)
#endif

VOID
Ext2SetVpbFlag (
    IN PVPB     Vpb,
    IN USHORT   Flag )
{
    KIRQL OldIrql;

    IoAcquireVpbSpinLock(&OldIrql);
    Vpb->Flags |= Flag;
    IoReleaseVpbSpinLock(OldIrql);
}

VOID
Ext2ClearVpbFlag (
    IN PVPB     Vpb,
    IN USHORT   Flag )
{
    KIRQL OldIrql;

    IoAcquireVpbSpinLock(&OldIrql);
    Vpb->Flags &= ~Flag;
    IoReleaseVpbSpinLock(OldIrql);
}

BOOLEAN
Ext2IsHandleCountZero(IN PEXT2_VCB Vcb)
{
    PEXT2_FCB   Fcb;
    PLIST_ENTRY List;
    BOOLEAN     Resize = Ext2IsResizeTool(Vcb);
    BOOLEAN     Zero = TRUE;

    /* Ext2QueryUnusedFcb moves Fcbs to a list of its own thread */
    ExAcquireResourceSharedLite(&Vcb->FcbLock, TRUE);

    for ( List = Vcb->FcbList.Flink;
            List != &Vcb->FcbList;
            List = List->Flink )  {

        Fcb = CONTAINING_RECORD(List, EXT2_FCB, Next);

        ASSERT((Fcb->Identifier.Type == EXT2FCB) &&
               (Fcb->Identifier.Size == sizeof(EXT2_FCB)));

        DEBUG(DL_INF, ( "Ext2IsHandleCountZero: Inode:%xh File:%S OpenHandleCount=%xh\n",
                        Fcb->Inode->i_ino, Fcb->Mcb->ShortName.Buffer, Fcb->OpenHandleCount));

        /* the windows of the Explorer have handles of directories */
        if (Fcb->OpenHandleCount && !(Resize && IsDirectory(Fcb))) {
            Zero = FALSE;
            break;
        }
    }

    ExReleaseResourceLite(&Vcb->FcbLock);

    return Zero;
}

NTSTATUS
Ext2LockVcb (IN PEXT2_VCB    Vcb,
             IN PFILE_OBJECT FileObject)
{
    NTSTATUS Status = STATUS_SUCCESS;

    __try {

        if (FlagOn(Vcb->Flags, VCB_VOLUME_LOCKED)) {
            DEBUG(DL_INF, ( "Ext2LockVolume: Volume is already locked.\n"));
            Status = STATUS_ACCESS_DENIED;
            __leave;
        }

        /* Disk Management waits for the new size with an open volume */
        if (Vcb->OpenHandleCount > (ULONG)(FileObject ? 1 : 0) &&
            !Ext2IsResizeTool(Vcb)) {
            DEBUG(DL_INF, ( "Ext2LockVcb: There are still opened files.\n"));

            Status = STATUS_ACCESS_DENIED;
            __leave;
        }

        if (!Ext2IsHandleCountZero(Vcb)) {
            DEBUG(DL_INF, ( "Ext2LockVcb: Thare are still opened files.\n"));

            Status = STATUS_ACCESS_DENIED;
            __leave;
        }

        SetLongFlag(Vcb->Flags, VCB_VOLUME_LOCKED);
        Ext2SetVpbFlag(Vcb->Vpb, VPB_LOCKED);
        Vcb->LockFile = FileObject;

        DEBUG(DL_INF, ( "Ext2LockVcb: Volume locked.\n"));

    } __finally {
        // Nothing
    }

    return Status;
}

NTSTATUS
Ext2LockVolume (IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIO_STACK_LOCATION IrpSp;
    PDEVICE_OBJECT  DeviceObject;
    PEXT2_VCB       Vcb = NULL;
    NTSTATUS        Status;
    BOOLEAN VcbResourceAcquired = FALSE;

    __try {

        ASSERT(IrpContext != NULL);

        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;

        Status = STATUS_UNSUCCESSFUL;

        //
        // This request is not allowed on the main device object
        //
        if (IsExt2FsDevice(DeviceObject)) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;

        ASSERT(Vcb != NULL);

        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

        ASSERT(IsMounted(Vcb));

        IrpSp = IoGetCurrentIrpStackLocation(IrpContext->Irp);

        Ext2TrimFinish(Vcb);

#if (_WIN32_WINNT >= 0x0500)
        Ext2WaitForLazyWriter(Vcb);
#endif
        ExAcquireResourceExclusiveLite(
            &Vcb->MainResource,
            TRUE            );

        VcbResourceAcquired = TRUE;

        /* flush dirty data before locking the volume */
        if (!IsVcbReadOnly(Vcb)) {
            Ext2FlushFiles(IrpContext, Vcb, FALSE);
            Ext2FlushVolume(IrpContext, Vcb, FALSE);
        }

        Status = Ext2LockVcb(Vcb, IrpSp->FileObject);

        if (NT_SUCCESS(Status) && IsVcbUsingJournalLock(Vcb)) {
            /* the owner of the lock can read and write the disk */
            ExReleaseResourceLite(&Vcb->MainResource);
            VcbResourceAcquired = FALSE;
            Ext2JournalSync(Vcb, TRUE);
            Ext2TrimLocked(Vcb);
        }

    } __finally {

        if (VcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }

        if (!IrpContext->ExceptionInProgress) {
            Ext2CompleteIrpContext(IrpContext,  Status);
        }
    }

    return Status;
}

NTSTATUS
Ext2UnlockVcb ( IN PEXT2_VCB    Vcb,
                IN PFILE_OBJECT FileObject )
{
    NTSTATUS        Status;

    __try {

        if (FileObject && FileObject->FsContext != Vcb) {
            Status = STATUS_NOT_LOCKED;
            __leave;
        }

        if (!FlagOn(Vcb->Flags, VCB_VOLUME_LOCKED)) {
            DEBUG(DL_ERR, ( ": Ext2UnlockVcb: Volume is not locked.\n"));
            Status = STATUS_NOT_LOCKED;
            __leave;
        }

        if (Vcb->LockFile == FileObject) {
            ClearFlag(Vcb->Flags, VCB_VOLUME_LOCKED);
            Ext2ClearVpbFlag(Vcb->Vpb, VPB_LOCKED);
            DEBUG(DL_INF, ( "Ext2UnlockVcb: Volume unlocked.\n"));
            Status = STATUS_SUCCESS;
        } else {
            Status = STATUS_NOT_LOCKED;
        }

    } __finally {
        // Nothing
    }

    return Status;
}

NTSTATUS
Ext2UnlockVolume (
    IN PEXT2_IRP_CONTEXT IrpContext
)
{
    PIO_STACK_LOCATION IrpSp = NULL;
    PDEVICE_OBJECT  DeviceObject = NULL;
    PEXT2_VCB       Vcb = NULL;
    NTSTATUS        Status;
    BOOLEAN         VcbResourceAcquired = FALSE;

    __try {

        ASSERT(IrpContext != NULL);
        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;
        IrpSp = IoGetCurrentIrpStackLocation(IrpContext->Irp);

        //
        // This request is not allowed on the main device object
        //
        if (IsExt2FsDevice(DeviceObject)) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        ASSERT(Vcb != NULL);
        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

        ExAcquireResourceExclusiveLite(
            &Vcb->MainResource,
            TRUE );
        VcbResourceAcquired = TRUE;

        Status = Ext2UnlockVcb(Vcb, IrpSp->FileObject);

    } __finally {

        if (VcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }

        if (!IrpContext->ExceptionInProgress) {
            Ext2CompleteIrpContext(IrpContext,  Status);
        }
    }

    return Status;
}

NTSTATUS
Ext2InvalidateVolumes ( IN PEXT2_IRP_CONTEXT IrpContext )
{
    NTSTATUS            Status;
    PIRP                Irp;
    PIO_STACK_LOCATION  IrpSp;

    PVPB                NewVpb = NULL;
    HANDLE              Handle;
    PLIST_ENTRY         ListEntry;

    ULONG               InputLength = 0;
    PFILE_OBJECT        FileObject;
    PDEVICE_OBJECT      DeviceObject;
    BOOLEAN             GlobalResourceAcquired = FALSE;

    LUID Privilege = {SE_TCB_PRIVILEGE, 0};

    __try {

        Irp   = IrpContext->Irp;
        IrpSp = IoGetCurrentIrpStackLocation(Irp);

        if (!IsExt2FsDevice(IrpSp->DeviceObject)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        if (!SeSinglePrivilegeCheck(Privilege, Irp->RequestorMode)) {
            Status = STATUS_PRIVILEGE_NOT_HELD;
            __leave;
        }

#ifndef _GNU_NTIFS_
        InputLength = IrpSp->Parameters.FileSystemControl.InputBufferLength;
#else
        InputLength = ((PEXTENDED_IO_STACK_LOCATION)(IrpSp))->
                      Parameters.FileSystemControl.InputBufferLength;
#endif

#if defined(_WIN64)
        if (IoIs32bitProcess(Irp)) {
            if (InputLength != sizeof(UINT32)) {
                Status = STATUS_INVALID_PARAMETER;
                __leave;
            }
            Handle = (HANDLE) LongToHandle( (*(PUINT32)Irp->AssociatedIrp.SystemBuffer) );
        } else
#endif
        {
            if (InputLength != sizeof(HANDLE)) {
                Status = STATUS_INVALID_PARAMETER;
                __leave;
            }
            Handle = *(PHANDLE)Irp->AssociatedIrp.SystemBuffer;
        }

        Status = ObReferenceObjectByHandle( Handle,
                                            0,
                                            *IoFileObjectType,
                                            KernelMode,
                                            &FileObject,
                                            NULL );

        if (!NT_SUCCESS(Status)) {
            __leave;
        } else {
            DeviceObject = FileObject->DeviceObject;
            ObDereferenceObject(FileObject);
        }

        ExAcquireResourceExclusiveLite(&Ext2Global->Resource,  TRUE);
        GlobalResourceAcquired = TRUE;

        ListEntry = Ext2Global->VcbList.Flink;
        while (ListEntry != &Ext2Global->VcbList)  {

            PEXT2_VCB Vcb = CONTAINING_RECORD(ListEntry, EXT2_VCB, Next);
            ListEntry = ListEntry->Flink;

            DEBUG(DL_DBG, ( "Ext2InvalidateVolumes: Vcb=%xh Vcb->Vpb=%xh "
                            "Blink = %p &Vcb->Next = %p\n",
                            Vcb, Vcb->Vpb, ListEntry->Blink, &Vcb->Next));

            if (Vcb->Vpb && (Vcb->Vpb->RealDevice == DeviceObject)) {

                DEBUG(DL_DBG, ( "Ext2InvalidateVolumes: Got Vcb=%xh Vcb->Vpb=%xh "
                                "Blink = %p &Vcb->Next = %p\n",
                                Vcb, Vcb->Vpb, ListEntry->Blink, &Vcb->Next));

                if (IsMounted(Vcb) &&
                    !IsFlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING) &&
                    !IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED)) {

                    /* The disk could be used by another volume now: as FAT does,
                       drop what is still in the cache and dismount the volume,
                       even if there are open files. */
                    ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
                    SetLongFlag(Vcb->Flags, VCB_DEVICE_REMOVED);
                    ExReleaseResourceLite(&Vcb->MainResource);

                    Ext2StopWrites(Vcb);
                    Ext2CheckDismount(IrpContext, Vcb, TRUE);

                } else {
                    Ext2CheckDismount(IrpContext, Vcb, FALSE);
                }
            }
        }

    } __finally {

        if (GlobalResourceAcquired) {
            ExReleaseResourceLite(&Ext2Global->Resource);
        }

        if (!IrpContext->ExceptionInProgress) {
            Ext2CompleteIrpContext(IrpContext,  Status);
        }
    }

    return Status;
}

NTSTATUS
Ext2AllowExtendedDasdIo(IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIO_STACK_LOCATION IrpSp;
    PEXT2_VCB Vcb;
    PEXT2_CCB Ccb;
    NTSTATUS  status;

    IrpSp = IoGetCurrentIrpStackLocation(IrpContext->Irp);

    Vcb = (PEXT2_VCB) IrpSp->FileObject->FsContext;
    Ccb = (PEXT2_CCB) IrpSp->FileObject->FsContext2;

    ASSERT(Vcb != NULL);

    ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
           (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

    ASSERT(IsMounted(Vcb));

    if (Ccb) {
        SetLongFlag(Ccb->Flags, CCB_ALLOW_EXTENDED_DASD_IO);
        status = STATUS_SUCCESS;
    } else {
        status = STATUS_INVALID_PARAMETER;
    }

    Ext2CompleteIrpContext(IrpContext, status);
    return status;
}

/*
 *  Ext2OplockRequest
 *
 *    oplock requests handler routine
 *
 *  Arguments:
 *    IrpContext: the ext2 irp context
 *
 *  Return Value:
 *    NTSTATUS:  The return status for the operation
 *
 */

NTSTATUS
Ext2OplockRequest (
    IN PEXT2_IRP_CONTEXT IrpContext
)
{
    NTSTATUS    Status;

    ULONG       FsCtrlCode;
    PDEVICE_OBJECT DeviceObject;
    PFILE_OBJECT   FileObject;

    PIRP Irp = NULL;
    PIO_STACK_LOCATION IrpSp;
    PEXTENDED_IO_STACK_LOCATION EIrpSp;

    PEXT2_VCB   Vcb = NULL;
    PEXT2_FCB   Fcb = NULL;
    PEXT2_CCB   Ccb = NULL;

    ULONG OplockCount = 0;

    BOOLEAN VcbResourceAcquired = FALSE;
    BOOLEAN FcbResourceAcquired = FALSE;

    ASSERT(IrpContext);

    __try {

        Irp = IrpContext->Irp;
        ASSERT(Irp);

        IrpSp = IoGetCurrentIrpStackLocation(Irp);
        ASSERT(IrpSp);
        EIrpSp = (PEXTENDED_IO_STACK_LOCATION)IrpSp;

        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;

        //
        // This request is not allowed on the main device object
        //
        if (IsExt2FsDevice(DeviceObject)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;

        ASSERT(Vcb != NULL);

        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

        ASSERT(IsMounted(Vcb));

        FileObject = IrpContext->FileObject;

        Fcb = (PEXT2_FCB) FileObject->FsContext;

        //
        // This request is not allowed on volumes
        //

        if (Fcb == NULL || Fcb->Identifier.Type == EXT2VCB) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        ASSERT((Fcb->Identifier.Type == EXT2FCB) &&
               (Fcb->Identifier.Size == sizeof(EXT2_FCB)));

        if (IsFlagOn(Fcb->Mcb->Flags, MCB_FILE_DELETED)) {
            Status = STATUS_FILE_DELETED;
            __leave;
        }

        Ccb = (PEXT2_CCB) FileObject->FsContext2;
        if (Ccb == NULL) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        ASSERT((Ccb->Identifier.Type == EXT2CCB) &&
               (Ccb->Identifier.Size == sizeof(EXT2_CCB)));

        FsCtrlCode = EIrpSp->Parameters.FileSystemControl.FsControlCode;

        switch (FsCtrlCode) {

        case FSCTL_REQUEST_OPLOCK_LEVEL_1:
        case FSCTL_REQUEST_OPLOCK_LEVEL_2:
        case FSCTL_REQUEST_BATCH_OPLOCK:

            VcbResourceAcquired =
                ExAcquireResourceSharedLite(
                    &Vcb->MainResource,
                    IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT) );

            ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

            FcbResourceAcquired =
                ExAcquireResourceExclusiveLite (
                    &Fcb->MainResource,
                    IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT));

            if (FsCtrlCode == FSCTL_REQUEST_OPLOCK_LEVEL_2) {
                OplockCount = (ULONG) FsRtlAreThereCurrentFileLocks(&Fcb->FileLockAnchor);
            } else {
                OplockCount = Fcb->OpenHandleCount;
            }

            break;

        case FSCTL_OPLOCK_BREAK_ACKNOWLEDGE:
        case FSCTL_OPBATCH_ACK_CLOSE_PENDING :
        case FSCTL_OPLOCK_BREAK_NOTIFY:
        case FSCTL_OPLOCK_BREAK_ACK_NO_2:

            FcbResourceAcquired =
                ExAcquireResourceSharedLite (
                    &Fcb->MainResource,
                    IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT));

            break;

        default:

            Ext2BugCheck(EXT2_BUGCHK_FSCTL, FsCtrlCode, 0, 0);
        }

        //
        //  Call the FsRtl routine to grant/acknowledge oplock.
        //

        Status = FsRtlOplockFsctrl( &Fcb->Oplock,
                                    Irp,
                                    OplockCount );

        //
        //  Set the flag indicating if Fast I/O is possible
        //

        Fcb->Header.IsFastIoPossible = Ext2IsFastIoPossible(Fcb);
        IrpContext->Irp = NULL;

    } __finally {

        if (FcbResourceAcquired) {
            ExReleaseResourceLite(&Fcb->MainResource);
        }

        if (VcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }

        if (!AbnormalTermination()) {
            Ext2CompleteIrpContext(IrpContext, Status);
        }
    }

    return Status;
}

NTSTATUS
Ext2IsVolumeDirty (
    IN PEXT2_IRP_CONTEXT IrpContext
)
{
    NTSTATUS status = STATUS_SUCCESS;
    PIRP  Irp;
    PEXTENDED_IO_STACK_LOCATION IrpSp;
    PEXT2_VCB Vcb;
    PULONG VolumeState;

    __try {

        Irp = IrpContext->Irp;
        IrpSp = (PEXTENDED_IO_STACK_LOCATION)IoGetCurrentIrpStackLocation(Irp);

        //
        //  Get a pointer to the output buffer.  Look at the system buffer field in the
        //  irp first.  Then the Irp Mdl.
        //

        if (Irp->AssociatedIrp.SystemBuffer != NULL) {

            VolumeState = Irp->AssociatedIrp.SystemBuffer;

        } else if (Irp->MdlAddress != NULL) {

            VolumeState = MmGetSystemAddressForMdl( Irp->MdlAddress );

        } else {

            status = STATUS_INVALID_USER_BUFFER;
            __leave;
        }

        if (IrpSp->Parameters.FileSystemControl.OutputBufferLength < sizeof(ULONG)) {
            status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        *VolumeState = 0;

        //
        //  Only the volume itself can be dirty.
        //

        Vcb = (PEXT2_VCB) IrpContext->DeviceObject->DeviceExtension;
        if (IsExt2FsDevice(IrpContext->DeviceObject) ||
            IrpSp->FileObject->FsContext != Vcb) {
            status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        if (!IsMounted(Vcb)) {
            status = STATUS_VOLUME_DISMOUNTED;
            __leave;
        }

        Ext2VerifyVcb(IrpContext, Vcb);

        //
        //  This is the state when the volume was mounted, like the drivers of
        //  Windows do. They don't report a volume that is only in use.
        //

        if (IsFlagOn(Vcb->Flags, VCB_NEEDS_REPAIR)) {
            SetFlag(*VolumeState, VOLUME_IS_DIRTY);
        }

        Irp->IoStatus.Information = sizeof(ULONG);

    } __finally {

        if (!IrpContext->ExceptionInProgress) {
            Ext2CompleteIrpContext(IrpContext,  status);
        }
    }

    return status;
}

/* Send the events for a damaged volume again, for users that have logged on after
   it was mounted */
static NTSTATUS
Ext2AlertDamagedVolume (
    IN PEXT2_IRP_CONTEXT IrpContext
)
{
    NTSTATUS            Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION  IrpSp = IoGetCurrentIrpStackLocation(IrpContext->Irp);
    PEXT2_VCB           Vcb = IrpContext->DeviceObject->DeviceExtension;
    PEXT2_CCB           Ccb = IrpSp->FileObject->FsContext2;

    if (IsExt2FsDevice(IrpContext->DeviceObject) ||
        IrpSp->FileObject->FsContext != Vcb) {
        Status = STATUS_INVALID_PARAMETER;
    } else if (Ccb == NULL || !IsFlagOn(Ccb->Flags, CCB_MANAGE_VOLUME)) {
        Status = STATUS_ACCESS_DENIED;
    } else if (!IsMounted(Vcb)) {
        Status = STATUS_VOLUME_DISMOUNTED;
    } else if (IsFlagOn(Vcb->Flags, VCB_NEEDS_REPAIR)) {
        Ext2SendMediaEvents(Vcb->RealDevice);
    }

    Ext2CompleteIrpContext(IrpContext, Status);
    return Status;
}

/* Let the volume be checked by e2fsck, used by "fsutil dirty set" */
NTSTATUS
Ext2MarkVolumeDirty (
    IN PEXT2_IRP_CONTEXT IrpContext
)
{
    NTSTATUS            Status = STATUS_SUCCESS;
    PIO_STACK_LOCATION  IrpSp;
    PEXT2_VCB           Vcb = NULL;
    PEXT2_CCB           Ccb;
    BOOLEAN             VcbResourceAcquired = FALSE;

    __try {

        IrpSp = IoGetCurrentIrpStackLocation(IrpContext->Irp);

        Vcb = (PEXT2_VCB) IrpContext->DeviceObject->DeviceExtension;
        if (IsExt2FsDevice(IrpContext->DeviceObject) ||
            IrpSp->FileObject->FsContext != Vcb) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        /* fsutil opens the volume without write access */
        Ccb = (PEXT2_CCB) IrpSp->FileObject->FsContext2;
        if (!IrpSp->FileObject->WriteAccess &&
            (Ccb == NULL || !IsFlagOn(Ccb->Flags, CCB_MANAGE_VOLUME))) {
            Status = STATUS_ACCESS_DENIED;
            __leave;
        }

        ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
        VcbResourceAcquired = TRUE;

        if (!IsMounted(Vcb)) {
            Status = STATUS_VOLUME_DISMOUNTED;
            __leave;
        }

        Ext2VerifyVcb(IrpContext, Vcb);

        if (IsVcbReadOnly(Vcb)) {
            Status = STATUS_MEDIA_WRITE_PROTECTED;
            __leave;
        }

        SetLongFlag(Vcb->Flags, VCB_NEEDS_REPAIR);
        ClearFlag(Vcb->SuperBlock->s_state, EXT4_VALID_FS);
        Ext2SaveSuper(IrpContext, Vcb);
        Status = Ext2FlushVolume(IrpContext, Vcb, FALSE);

    } __finally {

        if (VcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }

        if (!IrpContext->ExceptionInProgress) {
            Ext2CompleteIrpContext(IrpContext, Status);
        }
    }

    return Status;
}

NTSTATUS
Ext2QueryExtentMappings(
    IN PEXT2_IRP_CONTEXT   IrpContext,
    IN PEXT2_VCB           Vcb,
    IN PEXT2_FCB           Fcb,
    IN PLARGE_INTEGER      RequestVbn,
    OUT PLARGE_INTEGER *   pMappedRuns
)
{
    PLARGE_INTEGER      MappedRuns = NULL;
    PLARGE_INTEGER      PartialRuns = NULL;

    PEXT2_EXTENT        Chain = NULL;
    PEXT2_EXTENT        Extent = NULL;

    LONGLONG            Vbn = 0;
    ULONG               Length = 0;
    ULONG               i = 0;

    NTSTATUS            Status = STATUS_SUCCESS;

    __try {

        /* now building all the request extents */
        while (Vbn < RequestVbn->QuadPart) {

            Length = 0x80000000; /* 2g bytes */
            if (RequestVbn->QuadPart < Vbn + Length) {
                Length = (ULONG)(RequestVbn->QuadPart - Vbn);
            }

            /* build extents for sub-range */
            Extent = NULL;
            Status = Ext2BuildExtents(
                         IrpContext,
                         Vcb,
                         Fcb->Mcb,
                         Vbn,
                         Length,
                         FALSE,
                         &Extent);

            if (!NT_SUCCESS(Status)) {
                __leave;
            }

            if (Chain) {
                Ext2JointExtents(Chain, Extent);
            } else {
                Chain = Extent;
            }

            /* allocate extent array */
            PartialRuns = Ext2AllocatePool(
                              NonPagedPool,
                              (Ext2CountExtents(Chain) + 2) *
                              (2 * sizeof(LARGE_INTEGER)),
                              'RE2E');

            if (PartialRuns == NULL) {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                __leave;
            }
            RtlZeroMemory(  PartialRuns,
                            (Ext2CountExtents(Chain) + 2) *
                            (2 * sizeof(LARGE_INTEGER)));

            if (MappedRuns) {
                RtlMoveMemory(PartialRuns,
                              MappedRuns,
                              i * 2 * sizeof(LARGE_INTEGER));
                Ext2FreePool(MappedRuns, 'RE2E');
            }
            MappedRuns = PartialRuns;

            /* walk all the Mcb runs in Extent */
            for (; Extent != NULL; Extent = Extent->Next) {
                MappedRuns[i*2 + 0].QuadPart = Vbn + Extent->Offset;
                MappedRuns[i*2 + 1].QuadPart = Extent->Lba;
                i = i+1;
            }

            Vbn = Vbn + Length;
        }

        *pMappedRuns = MappedRuns;

    } __finally {

        if (!NT_SUCCESS(Status) || Status == STATUS_PENDING) {
            if (MappedRuns) {
                Ext2FreePool(MappedRuns, 'RE2E');
            }
            *pMappedRuns = NULL;
        }

        if (Chain) {
            Ext2DestroyExtentChain(Chain);
        }
    }

    return Status;
}

NTSTATUS
Ext2QueryRetrievalPointers (
    IN PEXT2_IRP_CONTEXT IrpContext
)
{
    PIRP                Irp = NULL;
    PIO_STACK_LOCATION  IrpSp;
    PEXTENDED_IO_STACK_LOCATION EIrpSp;

    PDEVICE_OBJECT      DeviceObject;
    PFILE_OBJECT        FileObject;

    PEXT2_VCB           Vcb = NULL;
    PEXT2_FCB           Fcb = NULL;
    PEXT2_CCB           Ccb = NULL;

    PLARGE_INTEGER      RequestVbn;
    PLARGE_INTEGER *    pMappedRuns;

    ULONG               InputSize;
    ULONG               OutputSize;

    NTSTATUS            Status = STATUS_SUCCESS;

    BOOLEAN FcbResourceAcquired = FALSE;

    __try {

        ASSERT(IrpContext);
        Irp = IrpContext->Irp;
        ASSERT(Irp);

        IrpSp = IoGetCurrentIrpStackLocation(Irp);
        EIrpSp = (PEXTENDED_IO_STACK_LOCATION)IrpSp;
        ASSERT(IrpSp);

        InputSize = EIrpSp->Parameters.FileSystemControl.InputBufferLength;
        OutputSize = EIrpSp->Parameters.FileSystemControl.OutputBufferLength;

        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;

        DbgBreak();

        /* This request is not allowed on the main device object */
        if (IsExt2FsDevice(DeviceObject)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        ASSERT(Vcb != NULL);
        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));
        ASSERT(IsMounted(Vcb));

        FileObject = IrpContext->FileObject;
        Fcb = (PEXT2_FCB) FileObject->FsContext;

        /* check Fcb is valid or not */
        if (Fcb == NULL || Fcb->Identifier.Type == EXT2VCB) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        ASSERT((Fcb->Identifier.Type == EXT2FCB) &&
               (Fcb->Identifier.Size == sizeof(EXT2_FCB)));
        if (IsFlagOn(Fcb->Mcb->Flags, MCB_FILE_DELETED)) {
            Status = STATUS_FILE_DELETED;
            __leave;
        }

        Ccb = (PEXT2_CCB) FileObject->FsContext2;
        if (Ccb == NULL) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        ASSERT((Ccb->Identifier.Type == EXT2CCB) &&
               (Ccb->Identifier.Size == sizeof(EXT2_CCB)));

        /* Is requstor in kernel and Fcb a paging file ? */
        if (Irp->RequestorMode != KernelMode ||
                !IsFlagOn(Fcb->Flags, FCB_PAGE_FILE) ||
                InputSize != sizeof(LARGE_INTEGER) ||
                OutputSize != sizeof(PVOID)) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        if (!ExAcquireResourceExclusiveLite (
                    &Fcb->MainResource, Ext2CanIWait())) {
            Status = STATUS_PENDING;
            __leave;
        }
        FcbResourceAcquired = TRUE;

        RequestVbn  = EIrpSp->Parameters.FileSystemControl.Type3InputBuffer;
        pMappedRuns = Irp->UserBuffer;

        DbgBreak();

        /* request size beyonds whole file size */
        if (RequestVbn->QuadPart >= Fcb->Header.AllocationSize.QuadPart) {
            Status = STATUS_END_OF_FILE;
            __leave;
        }

        Status = Ext2QueryExtentMappings(
                     IrpContext,
                     Vcb,
                     Fcb,
                     RequestVbn,
                     pMappedRuns
                 );

    } __finally {

        if (FcbResourceAcquired) {
            ExReleaseResourceLite(&Fcb->MainResource);
        }

        if (!AbnormalTermination()) {
            if (Status == STATUS_PENDING || Status == STATUS_CANT_WAIT) {
                Status = Ext2QueueRequest(IrpContext);
            } else {
                Ext2CompleteIrpContext(IrpContext, Status);
            }
        }
    }

    return Status;
}

/* Add a run that ends before NextVcn. Lcn is -1 for a hole. Returns FALSE if
   there is no more place in the buffer. */
static BOOLEAN
Ext2AddRetrievalPointer(
    IN PRETRIEVAL_POINTERS_BUFFER   RPSB,
    IN ULONG                        OutputSize,
    IN OUT PULONG                   Count,
    IN LONGLONG                     NextVcn,
    IN LONGLONG                     Lcn
)
{
    ULONG   i = *Count;

    if (FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents) +
            ((ULONGLONG)i + 1) * sizeof(RPSB->Extents[0]) > OutputSize) {
        return FALSE;
    }

    RPSB->Extents[i].NextVcn.QuadPart = NextVcn;
    RPSB->Extents[i].Lcn.QuadPart = Lcn;
    RPSB->ExtentCount = *Count = i + 1;

    return TRUE;
}

NTSTATUS
Ext2GetRetrievalPointers (
    IN PEXT2_IRP_CONTEXT IrpContext
)
{
    PIRP                Irp = NULL;
    PIO_STACK_LOCATION  IrpSp;
    PEXTENDED_IO_STACK_LOCATION EIrpSp;

    PDEVICE_OBJECT      DeviceObject;
    PFILE_OBJECT        FileObject;

    PEXT2_VCB           Vcb = NULL;
    PEXT2_FCB           Fcb = NULL;
    PEXT2_CCB           Ccb = NULL;

    PSTARTING_VCN_INPUT_BUFFER  SVIB;
    PRETRIEVAL_POINTERS_BUFFER  RPSB;

    PEXT2_EXTENT        Chain = NULL;
    PEXT2_EXTENT        Extent = NULL;

    LONGLONG            Vbn = 0;
    ULONG               Length = 0;
    LONGLONG            NextVcn = 0;
    ULONG               i = 0;

    ULONG               InputSize;
    ULONG               OutputSize;

    NTSTATUS            Status = STATUS_SUCCESS;

    BOOLEAN FcbResourceAcquired = FALSE;

    __try {

        ASSERT(IrpContext);
        Irp = IrpContext->Irp;
        ASSERT(Irp);

        IrpSp = IoGetCurrentIrpStackLocation(Irp);
        EIrpSp = (PEXTENDED_IO_STACK_LOCATION)IrpSp;
        ASSERT(IrpSp);

        InputSize = EIrpSp->Parameters.FileSystemControl.InputBufferLength;
        OutputSize = EIrpSp->Parameters.FileSystemControl.OutputBufferLength;

        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;

        /* This request is not allowed on the main device object */
        if (IsExt2FsDevice(DeviceObject)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        ASSERT(Vcb != NULL);
        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));
        ASSERT(IsMounted(Vcb));

        FileObject = IrpContext->FileObject;
        Fcb = (PEXT2_FCB) FileObject->FsContext;

        /* check Fcb is valid or not */
        if (Fcb == NULL || Fcb->Identifier.Type == EXT2VCB) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        ASSERT((Fcb->Identifier.Type == EXT2FCB) &&
               (Fcb->Identifier.Size == sizeof(EXT2_FCB)));

        if (IsFlagOn(Fcb->Mcb->Flags, MCB_FILE_DELETED)) {
            Status = STATUS_FILE_DELETED;
            __leave;
        }

        Ccb = (PEXT2_CCB) FileObject->FsContext2;
        if (Ccb == NULL) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        ASSERT((Ccb->Identifier.Type == EXT2CCB) &&
               (Ccb->Identifier.Size == sizeof(EXT2_CCB)));

        if (InputSize  < sizeof(STARTING_VCN_INPUT_BUFFER) ||
                OutputSize < sizeof(RETRIEVAL_POINTERS_BUFFER) ) {
            Status = STATUS_BUFFER_TOO_SMALL;
            __leave;
        }

        if (!ExAcquireResourceExclusiveLite (
                    &Fcb->MainResource, Ext2CanIWait())) {
            Status = STATUS_PENDING;
            __leave;
        }
        FcbResourceAcquired = TRUE;

        SVIB = (PSTARTING_VCN_INPUT_BUFFER)
               EIrpSp->Parameters.FileSystemControl.Type3InputBuffer;
        RPSB = (PRETRIEVAL_POINTERS_BUFFER) Ext2GetUserBuffer(Irp);

        /* probe user buffer */

        __try {
            if (Irp->RequestorMode != KernelMode) {
                ProbeForRead (SVIB, InputSize,  sizeof(UCHAR));
                ProbeForWrite(RPSB, OutputSize, sizeof(UCHAR));
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            Status = STATUS_INVALID_USER_BUFFER;
        }

        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        /* request size beyonds whole file size ? */
        DEBUG(DL_DBG, ("Ext2GetRetrievalPointers: Startin from Vbn: %I64xh\n",
                       SVIB->StartingVcn.QuadPart));
        Vbn = (SVIB->StartingVcn.QuadPart << BLOCK_BITS);
        if (Vbn >= Fcb->Header.AllocationSize.QuadPart ) {
            Status = STATUS_END_OF_FILE;
            __leave;
        }

        NextVcn = SVIB->StartingVcn.QuadPart;
        RPSB->StartingVcn.QuadPart = NextVcn;
        RPSB->ExtentCount = 0;

        /* now building all the request extents */
        while (Vbn < Fcb->Header.AllocationSize.QuadPart) {

            ASSERT(Chain == NULL);
            Length = 0x80000000; /* 2g bytes */
            if (Fcb->Header.AllocationSize.QuadPart < Vbn + Length) {
                Length = (ULONG)(Fcb->Header.AllocationSize.QuadPart - Vbn);
            }

            /* build extents for sub-range */
            Status = Ext2BuildExtents(
                         IrpContext,
                         Vcb,
                         Fcb->Mcb,
                         Vbn,
                         Length,
                         FALSE,
                         &Chain);

            if (!NT_SUCCESS(Status)) {
                DbgBreak();
                __leave;
            }

            /* fill user buffer of RETRIEVAL_POINTERS_BUFFER */
            for (Extent = Chain; Extent; Extent = Extent->Next) {

                DEBUG(DL_MAP, ("Ext2GetRetrievalPointers: %wZ %d Vbn = %I64xh Lbn = %I64xh\n",
                               &Fcb->Mcb->FullName, i,
                               ((Vbn + Extent->Offset) >> BLOCK_BITS),
                               Extent->Lba));

                /* there is a hole before this extent */
                if (((Vbn + Extent->Offset) >> BLOCK_BITS) > NextVcn) {
                    NextVcn = (Vbn + Extent->Offset) >> BLOCK_BITS;
                    if (!Ext2AddRetrievalPointer(RPSB, OutputSize, &i, NextVcn, -1)) {
                        Status = STATUS_BUFFER_OVERFLOW;
                        __leave;
                    }
                }

                NextVcn = (Vbn + Extent->Offset + Extent->Length +
                           BLOCK_SIZE - 1) >> BLOCK_BITS;
                if (!Ext2AddRetrievalPointer(RPSB, OutputSize, &i, NextVcn,
                                             Extent->Lba >> BLOCK_BITS)) {
                    Status = STATUS_BUFFER_OVERFLOW;
                    __leave;
                }
            }

            if (Chain) {
                Ext2DestroyExtentChain(Chain);
                Chain = NULL;
            }

            Vbn = Vbn + Length;
        }

        /* and there can be one at the end */
        if ((Vbn >> BLOCK_BITS) > NextVcn &&
            !Ext2AddRetrievalPointer(RPSB, OutputSize, &i, Vbn >> BLOCK_BITS, -1)) {
            Status = STATUS_BUFFER_OVERFLOW;
            __leave;
        }

#if 0
        {
            NTSTATUS _s;
            ULONG  _i = 0;
            LARGE_INTEGER RequestVbn = Fcb->Header.AllocationSize;
            PLARGE_INTEGER MappedRuns = NULL;

            _s = Ext2QueryExtentMappings(
                     IrpContext,
                     Vcb,
                     Fcb,
                     &RequestVbn,
                     &MappedRuns
                 );
            if (!NT_SUCCESS(_s) || NULL == MappedRuns) {
                DbgBreak();
                goto exit_to_get_rps;
            }

            while (MappedRuns[_i*2 + 0].QuadPart != 0 ||
                    MappedRuns[_i*2 + 1].QuadPart != 0 ) {
                DEBUG(DL_MAP, ("Ext2QueryExtentMappings: %wZ %d Vbn = %I64xh Lbn = %I64xh\n",
                               &Fcb->Mcb->FullName, _i,
                               MappedRuns[_i*2 + 0].QuadPart,
                               MappedRuns[_i*2 + 1].QuadPart));
                _i++;
            }

exit_to_get_rps:

            if (MappedRuns) {
                Ext2FreePool(MappedRuns, 'RE2E');
            }
        }
#endif

    } __finally {

        if (FcbResourceAcquired) {
            ExReleaseResourceLite(&Fcb->MainResource);
        }

        if (Chain) {
            Ext2DestroyExtentChain(Chain);
        }

        if (!AbnormalTermination()) {
            if (i > 0) {
                Irp->IoStatus.Information =
                    FIELD_OFFSET(RETRIEVAL_POINTERS_BUFFER, Extents) +
                    i * sizeof(RPSB->Extents[0]);
            }
            if (Status == STATUS_PENDING || Status == STATUS_CANT_WAIT) {
                Status = Ext2QueueRequest(IrpContext);
            } else {
                Ext2CompleteIrpContext(IrpContext, Status);
            }
        }
    }

    return Status;
}

NTSTATUS
Ext2GetRetrievalPointerBase (
    IN PEXT2_IRP_CONTEXT IrpContext
)
{
    PIRP                Irp = NULL;
    PIO_STACK_LOCATION  IrpSp;
    PEXTENDED_IO_STACK_LOCATION EIrpSp;

    PDEVICE_OBJECT      DeviceObject;
    PFILE_OBJECT        FileObject;

    PEXT2_VCB           Vcb = NULL;
    PEXT2_FCB           Fcb = NULL;
    PEXT2_CCB           Ccb = NULL;

    PLARGE_INTEGER      FileAreaOffset;

    ULONG               OutputSize;

    NTSTATUS            Status = STATUS_SUCCESS;

    BOOLEAN FcbResourceAcquired = FALSE;

    __try {

        ASSERT(IrpContext);
        Irp = IrpContext->Irp;
        ASSERT(Irp);

        IrpSp = IoGetCurrentIrpStackLocation(Irp);
        EIrpSp = (PEXTENDED_IO_STACK_LOCATION)IrpSp;
        ASSERT(IrpSp);

        OutputSize = EIrpSp->Parameters.FileSystemControl.OutputBufferLength;

        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;

        /* This request is not allowed on the main device object */
        if (IsExt2FsDevice(DeviceObject)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        ASSERT(Vcb != NULL);
        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));
        ASSERT(IsMounted(Vcb));

        FileObject = IrpContext->FileObject;
        Fcb = (PEXT2_FCB) FileObject->FsContext;

        /* check Fcb is valid or not */
        if (Fcb == NULL || Fcb->Identifier.Type == EXT2VCB) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        ASSERT((Fcb->Identifier.Type == EXT2FCB) &&
               (Fcb->Identifier.Size == sizeof(EXT2_FCB)));

        if (IsFlagOn(Fcb->Mcb->Flags, MCB_FILE_DELETED)) {
            Status = STATUS_FILE_DELETED;
            __leave;
        }

        Ccb = (PEXT2_CCB) FileObject->FsContext2;
        if (Ccb == NULL) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        ASSERT((Ccb->Identifier.Type == EXT2CCB) &&
               (Ccb->Identifier.Size == sizeof(EXT2_CCB)));

        if (OutputSize < sizeof(LARGE_INTEGER)) {
            Status = STATUS_BUFFER_TOO_SMALL;
            __leave;
        }

        if (!ExAcquireResourceExclusiveLite (
                    &Fcb->MainResource, Ext2CanIWait())) {
            Status = STATUS_PENDING;
            __leave;
        }
        FcbResourceAcquired = TRUE;

        FileAreaOffset = (PLARGE_INTEGER) Ext2GetUserBuffer(Irp);

        /* probe user buffer */

        __try {
            if (Irp->RequestorMode != KernelMode) {
                ProbeForWrite(FileAreaOffset, OutputSize, sizeof(UCHAR));
            }

        } __except(EXCEPTION_EXECUTE_HANDLER) {

            Status = STATUS_INVALID_USER_BUFFER;
        }

        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        DEBUG(DL_DBG, ("Ext2GetRetrievalPointerBase: FileAreaOffset is 0.\n"));

        FileAreaOffset->QuadPart = 0; // sector offset to the first allocatable unit on the filesystem

        Irp->IoStatus.Information = sizeof(LARGE_INTEGER);

    } __finally {

        if (FcbResourceAcquired) {
            ExReleaseResourceLite(&Fcb->MainResource);
        }

        if (!AbnormalTermination()) {
            if (Status == STATUS_PENDING || Status == STATUS_CANT_WAIT) {
                Status = Ext2QueueRequest(IrpContext);
            } else {
                Ext2CompleteIrpContext(IrpContext, Status);
            }
        }
    }

    return Status;
}

/* Is Name, such as X: or Volume{...}, the name of this volume ? */
static BOOLEAN
Ext2IsNameOfVolume (
    IN PEXT2_VCB            Vcb,
    IN PUNICODE_STRING      Name
)
{
    OBJECT_ATTRIBUTES           Attributes;
    UNICODE_STRING              Device;
    POBJECT_NAME_INFORMATION    Info = NULL;
    HANDLE                      Handle = NULL;
    PWCHAR                      Buffer = NULL;
    ULONG                       Length = 0;
    BOOLEAN                     Result = FALSE;

    InitializeObjectAttributes(&Attributes, Name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    if (!NT_SUCCESS(ZwOpenSymbolicLinkObject(&Handle, GENERIC_READ, &Attributes))) {
        return FALSE;
    }

    Buffer = Ext2AllocatePool(PagedPool, PAGE_SIZE, 'NL2E');
    Info = Ext2AllocatePool(PagedPool, PAGE_SIZE, 'NL2E');
    if (Buffer && Info) {
        Device.Buffer = Buffer;
        Device.Length = 0;
        Device.MaximumLength = PAGE_SIZE;
        if (NT_SUCCESS(ZwQuerySymbolicLinkObject(Handle, &Device, NULL)) &&
            NT_SUCCESS(ObQueryNameString(Vcb->Vpb->RealDevice, Info,
                                         PAGE_SIZE, &Length))) {
            Result = Info->Name.Length > 0 &&
                     RtlEqualUnicodeString(&Device, &Info->Name, TRUE);
        }
    }

    if (Buffer)
        Ext2FreePool(Buffer, 'NL2E');
    if (Info)
        Ext2FreePool(Info, 'NL2E');
    ZwClose(Handle);

    return Result;
}

/* Get the target to be stored in the symlink. A path from the root of the
   volume (absolute symlink or junction) is made relative to the directory of
   the link: Linux has no drive letters, and it could mount the volume anywhere.
   Target->Buffer is to be freed by the caller. */
static NTSTATUS
Ext2ReparseDataToTarget (
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN PREPARSE_DATA_BUFFER RDB,
    OUT PUNICODE_STRING     Target
)
{
    UNICODE_STRING  Prefix = RTL_CONSTANT_STRING(L"\\??\\");
    UNICODE_STRING  Path, Volume;
    PEXT2_MCB       Parent;
    ULONG           Depth = 0, Length, i;
    BOOLEAN         Relative = FALSE;

    if (RDB->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT) {
        Path.Buffer = (PWCHAR)((PUCHAR)RDB->MountPointReparseBuffer.PathBuffer +
                               RDB->MountPointReparseBuffer.SubstituteNameOffset);
        Path.Length = RDB->MountPointReparseBuffer.SubstituteNameLength;
    } else {
        Path.Buffer = (PWCHAR)((PUCHAR)RDB->SymbolicLinkReparseBuffer.PathBuffer +
                               RDB->SymbolicLinkReparseBuffer.SubstituteNameOffset);
        Path.Length = RDB->SymbolicLinkReparseBuffer.SubstituteNameLength;
        Relative = IsFlagOn(RDB->SymbolicLinkReparseBuffer.Flags, SYMLINK_FLAG_RELATIVE);
    }
    Path.Length &= ~1;
    Path.MaximumLength = Path.Length;
    if (Path.Length == 0) {
        return STATUS_IO_REPARSE_DATA_INVALID;
    }

    if (!Relative) {

        /* \??\X:\dir\file: only a target in this volume can be stored */
        if (!RtlPrefixUnicodeString(&Prefix, &Path, TRUE)) {
            return STATUS_NOT_SUPPORTED;
        }
        for (i = Prefix.Length / sizeof(WCHAR); i < Path.Length / sizeof(WCHAR); i++) {
            if (Path.Buffer[i] == L'\\')
                break;
        }
        Volume = Path;
        Volume.Length = Volume.MaximumLength = (USHORT)(i * sizeof(WCHAR));
        if (!Ext2IsNameOfVolume(Vcb, &Volume)) {
            return STATUS_NOT_SUPPORTED;
        }
        Path.Buffer += i;
        Path.Length -= Volume.Length;

    } else if (Path.Buffer[0] != L'\\') {

        /* already relative to the directory of the link */
        Target->Buffer = Ext2AllocatePool(PagedPool, Path.Length, 'NL2E');
        if (!Target->Buffer) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlCopyMemory(Target->Buffer, Path.Buffer, Path.Length);
        Target->Length = Target->MaximumLength = Path.Length;
        return STATUS_SUCCESS;
    }

    while (Path.Length && Path.Buffer[0] == L'\\') {
        Path.Buffer++;
        Path.Length -= sizeof(WCHAR);
    }
    while (Path.Length && Path.Buffer[Path.Length / sizeof(WCHAR) - 1] == L'\\') {
        Path.Length -= sizeof(WCHAR);
    }

    ExAcquireResourceSharedLite(&Vcb->McbLock, TRUE);
    for (Parent = Mcb->Parent; Parent && !IsMcbRoot(Parent); Parent = Parent->Parent) {
        Depth++;
    }
    ExReleaseResourceLite(&Vcb->McbLock);

    /* "..\" for every directory above the link, "." for the root itself */
    Length = Depth * 3 * sizeof(WCHAR) + Path.Length + sizeof(WCHAR);
    if (Length > USHRT_MAX) {
        return STATUS_NAME_TOO_LONG;
    }
    Target->Buffer = Ext2AllocatePool(PagedPool, Length, 'NL2E');
    if (!Target->Buffer) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    for (i = 0; i < Depth; i++) {
        RtlCopyMemory(&Target->Buffer[i * 3], L"..\\", 3 * sizeof(WCHAR));
    }
    i *= 3;
    if (Path.Length) {
        RtlCopyMemory(&Target->Buffer[i], Path.Buffer, Path.Length);
        i += Path.Length / sizeof(WCHAR);
    } else if (Depth) {
        i--;    /* no backslash at the end */
    } else {
        Target->Buffer[i++] = L'.';
    }
    Target->Length = (USHORT)(i * sizeof(WCHAR));
    Target->MaximumLength = (USHORT)Length;

    return STATUS_SUCCESS;
}

NTSTATUS
Ext2InspectReparseData(
    IN PREPARSE_DATA_BUFFER RDB,
    IN ULONG InputBufferLength
)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (!RDB) {
        Status = STATUS_INVALID_PARAMETER;
        goto out;
    }

    if (InputBufferLength < sizeof(REPARSE_DATA_BUFFER)) {
        Status = STATUS_BUFFER_OVERFLOW;
        goto out;
    }

    if (InputBufferLength < RDB->ReparseDataLength) {
        Status = STATUS_BUFFER_OVERFLOW;
        goto out;
    }

    if (RDB->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT) {
        if ((PUCHAR)RDB->MountPointReparseBuffer.PathBuffer
              + RDB->MountPointReparseBuffer.SubstituteNameOffset
              + RDB->MountPointReparseBuffer.SubstituteNameLength
            > (PUCHAR)RDB + InputBufferLength ) {
            Status = STATUS_BUFFER_OVERFLOW;
        }
        goto out;
    }

    if (RDB->ReparseTag != IO_REPARSE_TAG_SYMLINK) {
        Status = STATUS_NOT_IMPLEMENTED;
        goto out;
    }

    if ((PUCHAR)RDB->SymbolicLinkReparseBuffer.PathBuffer
          + RDB->SymbolicLinkReparseBuffer.SubstituteNameOffset
          + RDB->SymbolicLinkReparseBuffer.SubstituteNameLength
        > (PUCHAR)RDB + InputBufferLength ) {
        Status = STATUS_BUFFER_OVERFLOW;
        goto out;
    }

    if ((PUCHAR)RDB->SymbolicLinkReparseBuffer.PathBuffer
          + RDB->SymbolicLinkReparseBuffer.PrintNameOffset
          + RDB->SymbolicLinkReparseBuffer.PrintNameLength
        > (PUCHAR)RDB + InputBufferLength) {
        Status = STATUS_BUFFER_OVERFLOW;
        goto out;
    }

out:
    return Status;
}

VOID
Ext2InitializeReparseData(IN PREPARSE_DATA_BUFFER RDB, USHORT PathBufferLength)
{
    ASSERT(FIELD_OFFSET(REPARSE_DATA_BUFFER, SymbolicLinkReparseBuffer.SubstituteNameOffset) ==
           REPARSE_DATA_BUFFER_HEADER_SIZE);
    RDB->ReparseTag = IO_REPARSE_TAG_SYMLINK;
    RDB->ReparseDataLength = FIELD_OFFSET(REPARSE_DATA_BUFFER, SymbolicLinkReparseBuffer.PathBuffer) -
                             FIELD_OFFSET(REPARSE_DATA_BUFFER, GenericReparseBuffer.DataBuffer) +
                             PathBufferLength * sizeof(WCHAR);
    RDB->Reserved = 0;
    RDB->SymbolicLinkReparseBuffer.SubstituteNameOffset = PathBufferLength;
    RDB->SymbolicLinkReparseBuffer.SubstituteNameLength = PathBufferLength;
    RDB->SymbolicLinkReparseBuffer.PrintNameOffset = 0;
    RDB->SymbolicLinkReparseBuffer.PrintNameLength = PathBufferLength;
    RDB->SymbolicLinkReparseBuffer.Flags = SYMLINK_FLAG_RELATIVE;
    RtlZeroMemory(&RDB->SymbolicLinkReparseBuffer.PathBuffer, PathBufferLength * 2);
}

NTSTATUS
Ext2ReadSymlink (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN PVOID                Buffer,
    IN ULONG                Size,
    OUT PULONG              BytesRead
    )
{
    return Ext2ReadInode (  IrpContext,
                            Vcb,
                            Mcb,
                            0,
                            Buffer,
                            Size,
                            FALSE,
                            BytesRead);
}

NTSTATUS
Ext2GetReparsePoint (IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIRP                        Irp = NULL;
    PIO_STACK_LOCATION          IrpSp;
    PEXTENDED_IO_STACK_LOCATION EIrpSp;

    PDEVICE_OBJECT      DeviceObject;

    PEXT2_VCB           Vcb = NULL;
    PEXT2_CCB           Ccb = NULL;
    PEXT2_MCB           Mcb = NULL;

    NTSTATUS            Status = STATUS_UNSUCCESSFUL;
    BOOLEAN             MainResourceAcquired = FALSE;

    PVOID               OutputBuffer;
    ULONG               OutputBufferLength;
    ULONG               BytesRead = 0;

    PREPARSE_DATA_BUFFER RDB;

    UNICODE_STRING  UniName;
    OEM_STRING      OemName;
    
    PCHAR           OemNameBuffer = NULL;
    int             OemNameLength = 0, i;

    Ccb = IrpContext->Ccb;
    ASSERT(Ccb != NULL);
    ASSERT((Ccb->Identifier.Type == EXT2CCB) &&
           (Ccb->Identifier.Size == sizeof(EXT2_CCB)));
    DeviceObject = IrpContext->DeviceObject;
    Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
    Mcb = IrpContext->Fcb->Mcb;
    Irp = IrpContext->Irp;
    IrpSp = IoGetCurrentIrpStackLocation(Irp);
    
    __try {

        if (!Mcb || !IsInodeSymLink(&Mcb->Inode) ||
            !IsFlagOn(Ccb->Flags, CCB_OPEN_REPARSE_POINT)) {
            Status = STATUS_NOT_A_REPARSE_POINT;
            __leave;
        }

        OutputBuffer  = (PVOID)Irp->AssociatedIrp.SystemBuffer;
        OutputBufferLength = IrpSp->Parameters.FileSystemControl.OutputBufferLength;

        RDB = (PREPARSE_DATA_BUFFER)OutputBuffer;
        if (!RDB) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }
        if (OutputBufferLength < sizeof(REPARSE_DATA_BUFFER)) {
            Status = STATUS_BUFFER_OVERFLOW;
            __leave;
        }

        if (IsInodeEncrypted(Vcb, &Mcb->Inode)) {

            Status = Ext2CryptReadLink(IrpContext, Vcb, Mcb, &OemName);
            if (!NT_SUCCESS(Status)) {
                __leave;
            }
            OemNameBuffer = OemName.Buffer;

        } else {

            /* the path can't be longer than one block */
            OemNameLength = (ULONG)Mcb->Inode.i_size;
            if (Mcb->Inode.i_size <= 0 || Mcb->Inode.i_size > BLOCK_SIZE ||
                Mcb->Inode.i_size >= USHRT_MAX) {
                Status = STATUS_INVALID_PARAMETER;
                __leave;
            }
            OemName.Length = (USHORT)OemNameLength;
            OemName.MaximumLength = OemNameLength + 1;
            OemNameBuffer = OemName.Buffer = Ext2AllocatePool(NonPagedPool,
                                              OemName.MaximumLength,
                                              'NL2E');
            if (!OemNameBuffer) {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                __leave;
            }

            Status = Ext2ReadSymlink(IrpContext,
                                     Vcb,
                                     Mcb,
                                     OemNameBuffer,
                                     OemNameLength,
                                     &BytesRead
                                    );
            if (!NT_SUCCESS(Status)) {
                __leave;
            }
            OemName.Buffer[OemName.Length] = '\0';
        }
        for (i = 0;i < OemName.Length;i++) {
            if (OemName.Buffer[i] == '/') {
                OemName.Buffer[i] = '\\';
            }
        }

        if (OutputBufferLength - FIELD_OFFSET(REPARSE_DATA_BUFFER, SymbolicLinkReparseBuffer.PathBuffer) > USHRT_MAX) {
            UniName.Length = USHRT_MAX;
        } else {
            UniName.Length = (USHORT)OutputBufferLength - FIELD_OFFSET(REPARSE_DATA_BUFFER, SymbolicLinkReparseBuffer.PathBuffer);
        }
        UniName.MaximumLength = UniName.Length;
        UniName.Length = (USHORT)Ext2OEMToUnicodeSize(Vcb, &OemName);
        Irp->IoStatus.Information = FIELD_OFFSET(REPARSE_DATA_BUFFER, SymbolicLinkReparseBuffer.PathBuffer) + 2 * UniName.Length;
        if (UniName.MaximumLength < 2*UniName.Length) {
            Status = STATUS_BUFFER_TOO_SMALL;
            __leave;
        }

        Ext2InitializeReparseData(RDB, UniName.Length);
        UniName.Buffer = RDB->SymbolicLinkReparseBuffer.PathBuffer;
        /*
            (PWCHAR)((PUCHAR)&
             + RDB->SymbolicLinkReparseBuffer.SubstituteNameOffset);
         */
        Ext2OEMToUnicode(Vcb, &UniName, &OemName);
        RtlMoveMemory( (PUCHAR)RDB->SymbolicLinkReparseBuffer.PathBuffer +
                               RDB->SymbolicLinkReparseBuffer.SubstituteNameOffset,
                       UniName.Buffer, UniName.Length);
        
        Status = STATUS_SUCCESS;

    } __finally {
        
        if (OemNameBuffer) {
            Ext2FreePool(OemNameBuffer, 'NL2E');
        }

        if (!AbnormalTermination()) {
            if (Status == STATUS_PENDING || Status == STATUS_CANT_WAIT) {
                Status = Ext2QueueRequest(IrpContext);
            } else {
                Ext2CompleteIrpContext(IrpContext, Status);
            }
        }
    }
    
    return Status;
}

NTSTATUS
Ext2WriteSymlink (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN PVOID                Buffer,
    IN ULONG                Size,
    OUT PULONG              BytesWritten
)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PUCHAR   Data = (PUCHAR)(&Mcb->Inode.i_block[0]);
    PUCHAR   Block = NULL;

    if (Size >= EXT2_LINKLEN_IN_INODE) {

        /* the path and its final zero must fit in one block */
        if (Size >= BLOCK_SIZE) {
            Status = STATUS_NAME_TOO_LONG;
            goto out;
        }

        /* write the whole block: it could have been used before, and e2fsck
           takes a link for invalid if its path isn't followed by a zero */
        Block = Ext2AllocatePool(PagedPool, BLOCK_SIZE, 'NL2E');
        if (!Block) {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto out;
        }
        RtlZeroMemory(Block, BLOCK_SIZE);
        RtlCopyMemory(Block, Buffer, Size);

        /* initialize inode i_block[] */
        if (0 == Mcb->Inode.i_blocks || Ext2IsFastSymlink(Vcb, &Mcb->Inode)) {
            memset(Data, 0, EXT2_LINKLEN_IN_INODE);
            ClearFlag(Mcb->Inode.i_flags, EXT4_EXTENTS_FL);
            Ext2SaveInode(IrpContext, Vcb, &Mcb->Inode);
        }

        /* nothing is written after the end of the file */
        Mcb->Inode.i_size = Size;

        Status = Ext2WriteInode(IrpContext, Vcb, Mcb,
                                0, Block, BLOCK_SIZE,
                                FALSE, BytesWritten);
        if (!NT_SUCCESS(Status)) {
            Mcb->Inode.i_size = 0;
            goto out;
        }

    } else {

        /* free inode blocks before writing in line */
        if (Mcb->Inode.i_blocks) {
            LARGE_INTEGER Zero = {0, 0};
            Ext2TruncateFile(IrpContext, Vcb, Mcb, &Zero);
        }

        ClearFlag(Mcb->Inode.i_flags, EXT4_EXTENTS_FL);
        memset(Data, 0, EXT2_LINKLEN_IN_INODE);
        RtlCopyMemory(Data, Buffer, Size);
    }

    Mcb->Inode.i_size = Size;
    Ext2SaveInode(IrpContext, Vcb, &Mcb->Inode);

    if (BytesWritten) {
        *BytesWritten = Size;
    }

out:
    if (Block) {
        Ext2FreePool(Block, 'NL2E');
    }

    return Status;
}

NTSTATUS
Ext2SetReparsePoint (IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIRP                Irp = NULL;
    PIO_STACK_LOCATION  IrpSp;

    PDEVICE_OBJECT      DeviceObject;

    PEXT2_VCB           Vcb = NULL;
    PEXT2_FCB           Fcb = NULL;
    PEXT2_CCB           Ccb = NULL;
    PEXT2_MCB           Mcb = NULL;

    NTSTATUS            Status = STATUS_UNSUCCESSFUL;
    
    PVOID               InputBuffer;
    ULONG               InputBufferLength;
    ULONG               BytesWritten = 0;

    PEXT2_FCB           ParentDcb = NULL;   /* Dcb of it's current parent */
    PEXT2_MCB           ParentMcb = NULL;

    PREPARSE_DATA_BUFFER RDB;

    UNICODE_STRING      UniName;
    OEM_STRING          OemName;
    
    PCHAR               OemNameBuffer = NULL;
    int                 OemNameLength = 0, i;

    BOOLEAN             MainResourceAcquired = FALSE;
    BOOLEAN             FcbLockAcquired = FALSE;

    RtlZeroMemory(&UniName, sizeof(UNICODE_STRING));

    __try {

        Ccb = IrpContext->Ccb;
        ASSERT(Ccb != NULL);
        ASSERT((Ccb->Identifier.Type == EXT2CCB) &&
               (Ccb->Identifier.Size == sizeof(EXT2_CCB)));
        DeviceObject = IrpContext->DeviceObject;
        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        Fcb = IrpContext->Fcb;
        Mcb = Fcb->Mcb;
        Irp = IrpContext->Irp;
        IrpSp = IoGetCurrentIrpStackLocation(Irp);

        /* a handle can stay open when the volume is dismounted */
        if (!IsMounted(Vcb)) {
            Status = STATUS_VOLUME_DISMOUNTED;
            __leave;
        }
        if (FlagOn(Vcb->Flags, VCB_VOLUME_LOCKED)) {
            Status = STATUS_ACCESS_DENIED;
            __leave;
        }

        ExAcquireResourceExclusiveLite(&Vcb->FcbLock, TRUE);
        FcbLockAcquired = TRUE;

        ParentMcb = Mcb->Parent;
        ParentDcb = ParentMcb->Fcb;
        if (ParentDcb == NULL) {
            ParentDcb = Ext2AllocateFcb(Vcb, ParentMcb);
        }
        if (ParentDcb) {
            Ext2ReferXcb(&ParentDcb->ReferenceCount);
        }

        if (!Mcb)
            __leave;

        if (FcbLockAcquired) {
            ExReleaseResourceLite(&Vcb->FcbLock);
            FcbLockAcquired = FALSE;
        }

        if (!ExAcquireResourceSharedLite(
                    &Fcb->MainResource,
                    IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT) )) {
            Status = STATUS_PENDING;
            __leave;
        }
        MainResourceAcquired = TRUE;
        
        InputBuffer  = Irp->AssociatedIrp.SystemBuffer;
        InputBufferLength = IrpSp->Parameters.FileSystemControl.InputBufferLength;

        RDB = (PREPARSE_DATA_BUFFER)InputBuffer;
        Status = Ext2InspectReparseData(RDB, InputBufferLength);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        if (IsVcbReadOnly(Vcb)) {
            Status = STATUS_MEDIA_WRITE_PROTECTED;
            __leave;
        }

        /* the content would be lost */
        if (S_ISDIR(Mcb->Inode.i_mode)) {
            if (!Ext2IsDirectoryEmpty(IrpContext, Vcb, Mcb)) {
                Status = STATUS_DIRECTORY_NOT_EMPTY;
                __leave;
            }
        } else if (RDB->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT &&
                   !IsMcbDirectory(Mcb)) {
            Status = STATUS_NOT_A_DIRECTORY;
            __leave;
        } else if (S_ISREG(Mcb->Inode.i_mode) && Mcb->Inode.i_size) {
            Status = STATUS_NOT_SUPPORTED;
            __leave;
        }

        Status = Ext2ReparseDataToTarget(Vcb, Mcb, RDB, &UniName);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        OemNameLength = Ext2UnicodeToOEMSize(Vcb, &UniName);
        if (OemNameLength > USHRT_MAX) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }
        /* refused before the file is changed */
        if ((ULONG)OemNameLength >= BLOCK_SIZE) {
            Status = STATUS_NAME_TOO_LONG;
            __leave;
        }
        OemName.Length = (USHORT)OemNameLength;
        OemName.MaximumLength = OemNameLength + 1;
        OemNameBuffer = OemName.Buffer = Ext2AllocatePool(PagedPool,
                                          OemName.MaximumLength,
                                          'NL2E');
        if (!OemNameBuffer) {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            __leave;
        }

        Ext2UnicodeToOEM(Vcb, &OemName, &UniName);
        OemName.Buffer[OemName.Length] = '\0';
        for (i = 0;i < OemName.Length;i++) {
            if (OemName.Buffer[i] == '\\') {
                OemName.Buffer[i] = '/';
            }
        }

        /* the target of a link is encrypted too */
        if (IsInodeEncrypted(Vcb, &Mcb->Inode)) {
            PCHAR Raw = NULL;

            Status = Ext2CryptPrepare(IrpContext, Vcb, Mcb);
            if (NT_SUCCESS(Status)) {
                Status = Ext2CryptEncryptLink(Vcb, Mcb, OemNameBuffer,
                                              (ULONG)OemNameLength, &Raw,
                                              (PULONG)&OemNameLength);
            }
            if (!NT_SUCCESS(Status)) {
                __leave;
            }
            Ext2FreePool(OemNameBuffer, 'NL2E');
            OemNameBuffer = Raw;
        }

        /* free all data blocks of the inode (to be set as symlink) */
        {
            LARGE_INTEGER zero = {0};
            Status = Ext2TruncateFile(IrpContext, Vcb, Mcb, &zero);
        }

        /* decrease dir count of group desc and vcb stat */
        if (S_ISDIR(Mcb->Inode.i_mode)) {

            ULONG group = (Mcb->Inode.i_ino - 1) / INODES_PER_GROUP;
            Ext2UpdateGroupDirStat(IrpContext, Vcb, group);

            /* only the name is left, the reference of '.' is dropped */
            Mcb->Inode.i_nlink = 1;
        }

        /* overwrite inode mode as type SYMLINK */
        Ext2SaveInode(IrpContext, Vcb, &Mcb->Inode);
        SetFlag(Mcb->FileAttr, FILE_ATTRIBUTE_REPARSE_POINT);

        Status = Ext2WriteSymlink(IrpContext, Vcb, Mcb, OemNameBuffer,
                                  OemNameLength, &BytesWritten);
        if (NT_SUCCESS(Status)) {
            Ext2SetFileType(IrpContext, Vcb, ParentDcb, Mcb,
                            S_IFLNK | S_IRWXUGO);
            InterlockedIncrement(&Vcb->LinkGeneration);
        }

    } __finally {

        if (FcbLockAcquired) {
            ExReleaseResourceLite(&Vcb->FcbLock);
            FcbLockAcquired = FALSE;
        }

        if (MainResourceAcquired) {
            ExReleaseResourceLite(&Fcb->MainResource);
        }
        
        if (OemNameBuffer) {
            Ext2FreePool(OemNameBuffer, 'NL2E');
        }

        if (UniName.Buffer) {
            Ext2FreePool(UniName.Buffer, 'NL2E');
        }
        
        if (NT_SUCCESS(Status)) {
            Ext2NotifyReportChange(
                IrpContext,
                Vcb,
                Mcb,
                FILE_NOTIFY_CHANGE_ATTRIBUTES,
                FILE_ACTION_MODIFIED );
        }

        if (!AbnormalTermination()) {
            if (Status == STATUS_PENDING || Status == STATUS_CANT_WAIT) {
                Status = Ext2QueueRequest(IrpContext);
            } else {
                Ext2CompleteIrpContext(IrpContext, Status);
            }
        }

        if (ParentDcb) {
            Ext2ReleaseFcb(ParentDcb);
        }
    }
    
    return Status;
}

NTSTATUS
Ext2TruncateSymlink(
    PEXT2_IRP_CONTEXT IrpContext,
    PEXT2_VCB         Vcb,
    PEXT2_MCB         Mcb,
    ULONG             Size
    )
{
    NTSTATUS status = STATUS_SUCCESS;
    PUCHAR   data = (PUCHAR)&Mcb->Inode.i_block;
    ULONG    len = (ULONG)Mcb->Inode.i_size;
    LARGE_INTEGER NewSize;
    
    if (len < EXT2_LINKLEN_IN_INODE && Ext2IsFastSymlink(Vcb, &Mcb->Inode)) {

        RtlZeroMemory(data + Size, EXT2_LINKLEN_IN_INODE - Size);
        Mcb->Inode.i_size = Size;
        Ext2SaveInode(IrpContext, Vcb, &Mcb->Inode);

    } else {
        NewSize.QuadPart = Size;
        status = Ext2TruncateFile(IrpContext, Vcb, Mcb, &NewSize);
        if (!NT_SUCCESS(status)) {
            goto out;
        }
    }
    
out:
    return status;
}

/* FIXME: We can only handle one reparse point right now. */
NTSTATUS
Ext2DeleteReparsePoint (IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIRP                        Irp = NULL;

    PDEVICE_OBJECT      DeviceObject;

    PEXT2_VCB           Vcb = NULL;
    PEXT2_FCB           Fcb = NULL;
    PEXT2_CCB           Ccb = NULL;
    PEXT2_MCB           Mcb = NULL;

    PEXT2_FCB           ParentDcb = NULL;   /* Dcb of it's current parent */
    PEXT2_MCB           ParentMcb = NULL;

    NTSTATUS            Status = STATUS_UNSUCCESSFUL;

    BOOLEAN             FcbLockAcquired = FALSE;
    BOOLEAN             MainResourceAcquired = FALSE;
    

    __try {

        Ccb = IrpContext->Ccb;
        ASSERT(Ccb != NULL);
        ASSERT((Ccb->Identifier.Type == EXT2CCB) &&
               (Ccb->Identifier.Size == sizeof(EXT2_CCB)));
        DeviceObject = IrpContext->DeviceObject;
        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        Mcb = IrpContext->Fcb->Mcb;
        Irp = IrpContext->Irp;

        /* a handle can stay open when the volume is dismounted */
        if (!IsMounted(Vcb)) {
            Status = STATUS_VOLUME_DISMOUNTED;
            __leave;
        }
        if (FlagOn(Vcb->Flags, VCB_VOLUME_LOCKED)) {
            Status = STATUS_ACCESS_DENIED;
            __leave;
        }

        ExAcquireResourceExclusiveLite(&Vcb->FcbLock, TRUE);
        FcbLockAcquired = TRUE;

        ParentMcb = Mcb->Parent;
        ParentDcb = ParentMcb->Fcb;
        if (ParentDcb == NULL) {
            ParentDcb = Ext2AllocateFcb(Vcb, ParentMcb);
        }
        if (ParentDcb) {
            Ext2ReferXcb(&ParentDcb->ReferenceCount);
        }

        if (!Mcb || !IsInodeSymLink(&Mcb->Inode) ||
            !IsFlagOn(Ccb->Flags, CCB_OPEN_REPARSE_POINT)) {
            Status = STATUS_NOT_A_REPARSE_POINT;
            __leave;
        }

        Fcb = Ext2AllocateFcb (Vcb, Mcb);
        if (Fcb) {
            Ext2ReferXcb(&Fcb->ReferenceCount);
        } else {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            __leave;
        }

        if (FcbLockAcquired) {
            ExReleaseResourceLite(&Vcb->FcbLock);
            FcbLockAcquired = FALSE;
        }

        if (!ExAcquireResourceSharedLite(
                    &Fcb->MainResource,
                    IsFlagOn(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT) )) {
            Status = STATUS_PENDING;
            __leave;
        }
        MainResourceAcquired = TRUE;

        Status = Ext2TruncateSymlink(IrpContext, Vcb, Mcb, 0);
        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        /* inode is to be removed */
        SetFlag(Ccb->Flags, CCB_DELETE_ON_CLOSE);

    } __finally {

        if (FcbLockAcquired) {
            ExReleaseResourceLite(&Vcb->FcbLock);
        }

        if (MainResourceAcquired) {
            ExReleaseResourceLite(&Fcb->MainResource);
        }
        
        if (NT_SUCCESS(Status)) {
            Ext2NotifyReportChange(
                IrpContext,
                Vcb,
                Mcb,
                FILE_NOTIFY_CHANGE_ATTRIBUTES,
                FILE_ACTION_MODIFIED );

        }
        
        if (!AbnormalTermination()) {
            if (Status == STATUS_PENDING || Status == STATUS_CANT_WAIT) {
                Status = Ext2QueueRequest(IrpContext);
            } else {
                Ext2CompleteIrpContext(IrpContext, Status);
            }
        }

        if (ParentDcb) {
            Ext2ReleaseFcb(ParentDcb);
        }

        if (Fcb) {
            Ext2ReleaseFcb(Fcb);
        }
    }
    
    return Status;
}

/*
 * Only for a study, never to be merged: writes the requests of Windows to the
 * debug port of QEMU, and answers the ones about the size as the value
 * ResizeStudy of the service says.
 * 1: accept extend, 2: report NTFS as the name, 4: accept shrink, as long as
 * the filesystem fits. The name NTFS only for one program: 8 vds.exe,
 * 16 svchost.exe, 32 WmiPrvSE.exe, 64 mmc.exe, 256 only the service defragsvc.
 * 128: answers of NTFS about the volume, the end of a partition that is bigger
 * than its filesystem is free. 512: the clusters of the volume itself, one
 * extent. 1024: FSCTL_MARK_HANDLE accepted from the kernel.
 */
extern PCHAR PsGetProcessImageFileName(PEPROCESS Process);

VOID
Ext2StudyPrint(PCHAR What, ULONG Code, ULONG Length, PLONGLONG Data)
{
    static KSPIN_LOCK Lock;
    KIRQL           Irql;
    CHAR            Line[240];
    LARGE_INTEGER   Now;
    TIME_FIELDS     Time;
    int             i;

    KeQuerySystemTime(&Now);
    ExSystemTimeToLocalTime(&Now, &Now);
    RtlTimeToTimeFields(&Now, &Time);
    Line[0] = 0;
    _snprintf(Line, sizeof(Line) - 1,
              "%02d:%02d:%02d %s %s %x in %u: %I64x %I64x pid %u\n",
              Time.Hour, Time.Minute, Time.Second,
              PsGetProcessImageFileName(PsGetCurrentProcess()),
              What, Code, Length, Data ? Data[0] : 0, Data ? Data[1] : 0,
              HandleToULong(PsGetCurrentProcessId()));
    Line[sizeof(Line) - 1] = 0;
    KeAcquireSpinLock(&Lock, &Irql);    /* one line at a time */
    for (i = 0; Line[i]; i++) {
        WRITE_PORT_UCHAR((PUCHAR)0xE9, (UCHAR)Line[i]);
    }
    KeReleaseSpinLock(&Lock, Irql);
}

ULONG
Ext2StudyMode(VOID)
{
    RTL_QUERY_REGISTRY_TABLE    Table[2];
    ULONG                       Mode = 0;

    RtlZeroMemory(Table, sizeof(Table));
    Table[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    Table[0].Name = L"ResizeStudy";
    Table[0].EntryContext = &Mode;
    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES,
                    L"Ext2Fsd\\Parameters", Table, NULL, NULL))) {
        Mode = 0;
    }
    return Mode;
}

BOOLEAN Ext2IsDefragService(PEPROCESS Process); /* resize.c */

BOOLEAN
Ext2StudyNtfs(VOID)
{
    PCHAR       Name = PsGetProcessImageFileName(PsGetCurrentProcess());
    ULONG       Mode = Ext2StudyMode();
    BOOLEAN     Defrag = FALSE, Ntfs;
    LONGLONG    Data[2];

    if (_stricmp(Name, "svchost.exe") == 0) {
        Defrag = Ext2IsDefragService(PsGetCurrentProcess());
    }
    Ntfs = (Mode & 2) ||
           ((Mode & 8) && _stricmp(Name, "vds.exe") == 0) ||
           ((Mode & 16) && _stricmp(Name, "svchost.exe") == 0) ||
           ((Mode & 32) && _stricmp(Name, "WmiPrvSE.exe") == 0) ||
           ((Mode & 64) && _stricmp(Name, "mmc.exe") == 0) ||
           ((Mode & 256) && Defrag);
    Data[0] = Ntfs;
    Data[1] = Defrag;
    Ext2StudyPrint("NAME", 0, 0, Data);
    return Ntfs;
}

/* only commits a size that the filesystem fits in, it isn't changed here */
static NTSTATUS
Ext2StudyShrink(PEXT2_VCB Vcb, PIRP Irp, ULONG Length)
{
    PSHRINK_VOLUME_INFORMATION  Info = Irp->AssociatedIrp.SystemBuffer;

    if (!(Ext2StudyMode() & 4)) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    if (Info == NULL || Length < sizeof(*Info)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Info->ShrinkRequestType != ShrinkAbort &&
        (ULONGLONG)Info->NewNumberOfSectors * Vcb->DiskGeometry.BytesPerSector <
        ext3_blocks_count(SUPER_BLOCK) * BLOCK_SIZE) {
        return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

/* what the partition has now, it can have changed since the mount */
ULONGLONG
Ext2StudyLength(PEXT2_VCB Vcb)
{
    GET_LENGTH_INFORMATION  Length = {0};
    ULONG                   Size = sizeof(Length);

    if (NT_SUCCESS(Ext2DiskIoControl(Vcb->TargetDeviceObject,
                                     IOCTL_DISK_GET_LENGTH_INFO, NULL, 0,
                                     &Length, &Size))) {
        Vcb->PartitionInformation.PartitionLength = Length.Length;
    }
    return (ULONGLONG)Vcb->PartitionInformation.PartitionLength.QuadPart;
}

/* the clusters of the volume, if this is a handle of the volume */
static BOOLEAN
Ext2StudyVolumePointers(PEXT2_IRP_CONTEXT IrpContext, PNTSTATUS Status)
{
    PEXT2_VCB                   Vcb = (PEXT2_VCB)IrpContext->DeviceObject->DeviceExtension;
    PIRP                        Irp = IrpContext->Irp;
    PEXTENDED_IO_STACK_LOCATION Sp = (PEXTENDED_IO_STACK_LOCATION)IoGetCurrentIrpStackLocation(Irp);
    PEXT2_FCBVCB                Xcb;
    PRETRIEVAL_POINTERS_BUFFER  Out = Irp->UserBuffer;
    LONGLONG                    Data[2], Total;

    if (IsExt2FsDevice(IrpContext->DeviceObject) || !(Ext2StudyMode() & 512) ||
        IrpContext->FileObject == NULL) {
        return FALSE;
    }
    Xcb = (PEXT2_FCBVCB)IrpContext->FileObject->FsContext;
    if (Xcb == NULL || Xcb->Identifier.Type != EXT2VCB) {
        return FALSE;
    }
    Total = (LONGLONG)TOTAL_BLOCKS;
    if (Ext2StudyMode() & 128) {
        Total = (LONGLONG)max((ULONGLONG)Total, Ext2StudyLength(Vcb) / BLOCK_SIZE);
    }
    *Status = STATUS_SUCCESS;
    if (Sp->Parameters.FileSystemControl.InputBufferLength < sizeof(STARTING_VCN_INPUT_BUFFER) ||
        Sp->Parameters.FileSystemControl.OutputBufferLength < sizeof(RETRIEVAL_POINTERS_BUFFER)) {
        *Status = STATUS_BUFFER_TOO_SMALL;
        return TRUE;
    }
    Data[0] = -1;
    Data[1] = Total;
    __try {
        if (Irp->RequestorMode != KernelMode) {
            ProbeForRead(Sp->Parameters.FileSystemControl.Type3InputBuffer, sizeof(STARTING_VCN_INPUT_BUFFER), 1);
            ProbeForWrite(Out, sizeof(RETRIEVAL_POINTERS_BUFFER), 1);
        }
        Data[0] = ((PSTARTING_VCN_INPUT_BUFFER)Sp->Parameters.FileSystemControl.Type3InputBuffer)->StartingVcn.QuadPart;
        if (Data[0] < 0 || Data[0] >= Total) {
            *Status = STATUS_END_OF_FILE;
        } else {
            Out->ExtentCount = 1;
            Out->StartingVcn.QuadPart = 0;
            Out->Extents[0].NextVcn.QuadPart = Total;
            Out->Extents[0].Lcn.QuadPart = 0;
            Irp->IoStatus.Information = sizeof(RETRIEVAL_POINTERS_BUFFER);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *Status = STATUS_INVALID_USER_BUFFER;
    }
    Ext2StudyPrint("VOLUME-POINTERS", *Status, 0, Data);
    return TRUE;
}

static NTSTATUS
Ext2StudyNtfsData(PEXT2_VCB Vcb, PIRP Irp, ULONG Length)
{
    PNTFS_VOLUME_DATA_BUFFER    Data = Irp->AssociatedIrp.SystemBuffer;
    ULONGLONG                   Size = Ext2StudyLength(Vcb);

    if (!(Ext2StudyMode() & 128)) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    if (Data == NULL || Length < sizeof(*Data)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    RtlZeroMemory(Data, sizeof(*Data));
    Data->VolumeSerialNumber.QuadPart = 0x4558544653ULL;
    Data->BytesPerSector = Vcb->DiskGeometry.BytesPerSector;
    Data->BytesPerCluster = BLOCK_SIZE;
    Data->NumberSectors.QuadPart = Size / Data->BytesPerSector;
    Data->TotalClusters.QuadPart = Size / BLOCK_SIZE;
    Data->FreeClusters.QuadPart = Data->TotalClusters.QuadPart -
                                  ext3_blocks_count(SUPER_BLOCK) +
                                  ext3_free_blocks_count(SUPER_BLOCK);
    Data->BytesPerFileRecordSegment = 1024;
    Data->MftValidDataLength.QuadPart = 1024 * 1024;
    Data->MftStartLcn.QuadPart = 1;
    Data->Mft2StartLcn.QuadPart = 2;
    Data->MftZoneStart.QuadPart = 1;
    Data->MftZoneEnd.QuadPart = 2;
    Irp->IoStatus.Information = sizeof(*Data);
    return STATUS_SUCCESS;
}

NTSTATUS
Ext2UserFsRequest (IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIRP                Irp;
    PIO_STACK_LOCATION  IoStackLocation;
    ULONG               FsControlCode;
    NTSTATUS            Status;

    ASSERT(IrpContext);

    ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
           (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

    Irp = IrpContext->Irp;
    IoStackLocation = IoGetCurrentIrpStackLocation(Irp);

#ifndef _GNU_NTIFS_
    FsControlCode =
        IoStackLocation->Parameters.FileSystemControl.FsControlCode;
#else
    FsControlCode = ((PEXTENDED_IO_STACK_LOCATION)
                     IoStackLocation)->Parameters.FileSystemControl.FsControlCode;
#endif

    /* the input is only read here if it is in the system buffer */
    {
        PEXTENDED_IO_STACK_LOCATION Sp = (PEXTENDED_IO_STACK_LOCATION)IoStackLocation;
        LONGLONG Data[2] = { 0, 0 };
        ULONG    Size = Sp->Parameters.FileSystemControl.InputBufferLength;

        if ((FsControlCode & 3) == METHOD_BUFFERED && Irp->AssociatedIrp.SystemBuffer) {
            RtlCopyMemory(Data, Irp->AssociatedIrp.SystemBuffer, min(Size, sizeof(Data)));
        }
        Ext2StudyPrint("FSCTL", FsControlCode, Size, Data);
    }

    /* Disk Management and diskpart as they will be, only without a study value */
    if (Ext2StudyMode() == 0 && Ext2ResizeFsControl(IrpContext, FsControlCode, &Status)) {
        Ext2StudyPrint("RESIZE-RESULT", FsControlCode, (ULONG)Status, NULL);
        return Status;
    }

    switch (FsControlCode) {

    case FSCTL_EXTEND_VOLUME:
    case FSCTL_SHRINK_VOLUME:
    case FSCTL_GET_NTFS_VOLUME_DATA:
    {
        PEXTENDED_IO_STACK_LOCATION Sp = (PEXTENDED_IO_STACK_LOCATION)IoStackLocation;
        PEXT2_VCB Vcb = (PEXT2_VCB)IrpContext->DeviceObject->DeviceExtension;

        if (IsExt2FsDevice(IrpContext->DeviceObject)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
        } else if (FsControlCode == FSCTL_EXTEND_VOLUME) {
            Status = (Ext2StudyMode() & 1) ? STATUS_SUCCESS : STATUS_INVALID_DEVICE_REQUEST;
        } else if (FsControlCode == FSCTL_SHRINK_VOLUME) {
            Status = Ext2StudyShrink(Vcb, Irp, Sp->Parameters.FileSystemControl.InputBufferLength);
        } else {
            Status = Ext2StudyNtfsData(Vcb, Irp, Sp->Parameters.FileSystemControl.OutputBufferLength);
        }
        Ext2CompleteIrpContext(IrpContext, Status);
        break;
    }

    case FSCTL_GET_REPARSE_POINT:
        Status = Ext2GetReparsePoint(IrpContext);
        break;
        
    case FSCTL_SET_REPARSE_POINT:
        Status = Ext2SetReparsePoint(IrpContext);
        break;
        
    case FSCTL_DELETE_REPARSE_POINT:
        Status = Ext2DeleteReparsePoint(IrpContext);
        break;

    case FSCTL_LOCK_VOLUME:
        Status = Ext2LockVolume(IrpContext);
        break;

    case FSCTL_UNLOCK_VOLUME:
        Status = Ext2UnlockVolume(IrpContext);
        break;

    case FSCTL_DISMOUNT_VOLUME:
        Status = Ext2DismountVolume(IrpContext);
        break;

    case FSCTL_IS_VOLUME_MOUNTED:
        Status = Ext2IsVolumeMounted(IrpContext);
        break;

    case FSCTL_INVALIDATE_VOLUMES:
        Status = Ext2InvalidateVolumes(IrpContext);
        break;

#if (_WIN32_WINNT >= 0x0500)
    case FSCTL_ALLOW_EXTENDED_DASD_IO:
        Status = Ext2AllowExtendedDasdIo(IrpContext);
        break;
#endif //(_WIN32_WINNT >= 0x0500)

    case FSCTL_REQUEST_OPLOCK_LEVEL_1:
    case FSCTL_REQUEST_OPLOCK_LEVEL_2:
    case FSCTL_REQUEST_BATCH_OPLOCK:
    case FSCTL_OPLOCK_BREAK_ACKNOWLEDGE:
    case FSCTL_OPBATCH_ACK_CLOSE_PENDING:
    case FSCTL_OPLOCK_BREAK_NOTIFY:
    case FSCTL_OPLOCK_BREAK_ACK_NO_2:

        Status = Ext2OplockRequest(IrpContext);
        break;

    case FSCTL_IS_VOLUME_DIRTY:
        Status = Ext2IsVolumeDirty(IrpContext);
        break;

    case FSCTL_MARK_VOLUME_DIRTY:
        Status = Ext2MarkVolumeDirty(IrpContext);
        break;

    case FSCTL_EXT2_ALERT_DAMAGE:
        Status = Ext2AlertDamagedVolume(IrpContext);
        break;

    case FSCTL_QUERY_RETRIEVAL_POINTERS:
        Status = Ext2QueryRetrievalPointers(IrpContext);
        break;

    case FSCTL_MARK_HANDLE:
        Status = (Irp->RequestorMode == KernelMode && (Ext2StudyMode() & 1024)) ?
                 STATUS_SUCCESS : STATUS_INVALID_DEVICE_REQUEST;
        Ext2CompleteIrpContext(IrpContext, Status);
        break;

    case FSCTL_GET_RETRIEVAL_POINTERS:
        if (Ext2StudyVolumePointers(IrpContext, &Status)) {
            Ext2CompleteIrpContext(IrpContext, Status);
            break;
        }
        Status = Ext2GetRetrievalPointers(IrpContext);
        break;

    case FSCTL_GET_RETRIEVAL_POINTER_BASE:
        Status = Ext2GetRetrievalPointerBase(IrpContext);
        break;

    case FSCTL_EXT2_TRIM_FREE_SPACE:
        Status = Ext2TrimFreeSpace(IrpContext);
        break;

    case FSCTL_EXT2_ENCRYPTION_KEY:
        Status = Ext2CryptControl(IrpContext);
        break;

    case FSCTL_GET_VOLUME_BITMAP:
        Status = Ext2GetVolumeBitmap(IrpContext);
        break;

    case FSCTL_MOVE_FILE:
        Status = Ext2MoveFile(IrpContext);
        break;

    default:

        DEBUG(DL_INF, ( "Ext2UserFsRequest: Invalid User Request: %xh.\n", FsControlCode));
        Status = STATUS_INVALID_DEVICE_REQUEST;

        Ext2CompleteIrpContext(IrpContext,  Status);
    }

    Ext2StudyPrint("RESULT", FsControlCode, (ULONG)Status, NULL);

    return Status;
}

BOOLEAN
Ext2IsMediaWriteProtected (
    IN PEXT2_IRP_CONTEXT   IrpContext,
    IN PDEVICE_OBJECT TargetDevice
)
{
    PIRP            Irp;
    KEVENT          Event;
    NTSTATUS        Status;
    IO_STATUS_BLOCK IoStatus;
    ULONG           InfoSize;
    PARTITION_INFORMATION_EX Info;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Irp = IoBuildDeviceIoControlRequest( IOCTL_DISK_IS_WRITABLE,
                                         TargetDevice,
                                         NULL,
                                         0,
                                         NULL,
                                         0,
                                         FALSE,
                                         &Event,
                                         &IoStatus );

    if (Irp == NULL) {
        return FALSE;
    }

    SetFlag(IoGetNextIrpStackLocation(Irp)->Flags, SL_OVERRIDE_VERIFY_VOLUME);

    Status = IoCallDriver(TargetDevice, Irp);

    if (Status == STATUS_PENDING) {
        LARGE_INTEGER Timeout;
        Timeout.QuadPart = (LONGLONG)-30 * 10 * 1000 * 1000; /* 30 seconds */

        Status = KeWaitForSingleObject( &Event,
                                      Executive,
                                      KernelMode,
                                      FALSE,
                                      &Timeout );

        if (Status == STATUS_TIMEOUT) {
            IoCancelIrp(Irp);
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = STATUS_IO_TIMEOUT;
        } else {
            Status = IoStatus.Status;
        }
    }

    if (Status == STATUS_MEDIA_WRITE_PROTECTED) {
        return TRUE;
    }

    /*
     * Windows only write protects a partition with the read-only GPT attribute
     * if its type is "basic data". The attribute has the same value for Linux
     * partitions.
     */

    InfoSize = sizeof(PARTITION_INFORMATION_EX);
    Status = Ext2DiskIoControl( TargetDevice,
                                IOCTL_DISK_GET_PARTITION_INFO_EX,
                                NULL,
                                0,
                                &Info,
                                &InfoSize );

    return (BOOLEAN)(NT_SUCCESS(Status) &&
                     Info.PartitionStyle == PARTITION_STYLE_GPT &&
                     IsFlagOn(Info.Gpt.Attributes,
                              GPT_BASIC_DATA_ATTRIBUTE_READ_ONLY));
}

NTSTATUS
Ext2MountVolume (IN PEXT2_IRP_CONTEXT IrpContext)
{
    PDEVICE_OBJECT              MainDeviceObject;
    BOOLEAN                     GlobalDataResourceAcquired = FALSE;
    PIRP                        Irp;
    PIO_STACK_LOCATION          IoStackLocation;
    PDEVICE_OBJECT              TargetDeviceObject, MountDeviceObject;
    PEXT2_LUKS_DEVICE           Luks = NULL;
    NTSTATUS                    Status = STATUS_UNRECOGNIZED_VOLUME;
    PDEVICE_OBJECT              VolumeDeviceObject = NULL;
    PEXT2_VCB                   Vcb = NULL, OldVcb = NULL;
    PVPB                        OldVpb = NULL, Vpb = NULL;
    PEXT2_SUPER_BLOCK           Ext2Sb = NULL;
    ULONG                       dwBytes, ChangeCount;
    DISK_GEOMETRY               DiskGeometry;
    LARGE_INTEGER               SysTime, LinuxTime;

    __try {

        ASSERT(IrpContext != NULL);
        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        MainDeviceObject = IrpContext->DeviceObject;

        //
        //  Make sure we can wait.
        //

        SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_WAIT);

        //
        // This request is only allowed on the main device object
        //
        if (!IsExt2FsDevice(MainDeviceObject)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        if (IsFlagOn(Ext2Global->Flags, EXT2_UNLOAD_PENDING)) {
            Status = STATUS_UNRECOGNIZED_VOLUME;
            __leave;
        }

#if 0
        if (IrpContext->RealDevice->Size >= sizeof(ULONG) + sizeof(DEVICE_OBJECT) &&
                *((PULONG)IrpContext->RealDevice->DeviceExtension) == 'DSSA') {
        } else {
            Status = STATUS_UNRECOGNIZED_VOLUME;
            __leave;
        }
#endif

        Irp = IrpContext->Irp;
        IoStackLocation = IoGetCurrentIrpStackLocation(Irp);
        TargetDeviceObject =
            IoStackLocation->Parameters.MountVolume.DeviceObject;

        /* The media could have been changed. There is nothing to verify on the
           volume we are going to mount, but reading it would fail. */
        Status = Ext2CheckMedia(TargetDeviceObject, &ChangeCount);
        if (Status == STATUS_NO_MEDIA_IN_DEVICE) {
            __leave;
        }
        ClearFlag(IoStackLocation->Parameters.MountVolume.Vpb->RealDevice->Flags,
                  DO_VERIFY_VOLUME);

        /* the decrypted device, if it is a LUKS volume that the user unlocked */
        MountDeviceObject = TargetDeviceObject;
        Luks = Ext2LuksGetDevice(IoStackLocation->Parameters.MountVolume.Vpb->RealDevice,
                                 &TargetDeviceObject);

        dwBytes = sizeof(DISK_GEOMETRY);
        Status = Ext2DiskIoControl(
                     TargetDeviceObject,
                     IOCTL_DISK_GET_DRIVE_GEOMETRY,
                     NULL,
                     0,
                     &DiskGeometry,
                     &dwBytes );

        if (!NT_SUCCESS(Status)) {
            __leave;
        }

        Status = IoCreateDevice(
                     MainDeviceObject->DriverObject,
                     sizeof(EXT2_VCB),
                     NULL,
                     FILE_DEVICE_DISK_FILE_SYSTEM,
                     0,
                     FALSE,
                     &VolumeDeviceObject );

        if (!NT_SUCCESS(Status)) {
            __leave;
        }
        INC_MEM_COUNT(PS_VCB, VolumeDeviceObject, sizeof(EXT2_VCB));

#ifdef _PNP_POWER_
        /* don't care about power management requests */
        VolumeDeviceObject->DeviceObjectExtension->PowerControlNeeded = FALSE;
#endif

        VolumeDeviceObject->StackSize = (CCHAR)(TargetDeviceObject->StackSize + 1);
        ClearFlag(VolumeDeviceObject->Flags, DO_DEVICE_INITIALIZING);

/*
        These are for buffer-address alignment requirements.
        Never do this check, unless you want fail user requests :)

        if (TargetDeviceObject->AlignmentRequirement >
                VolumeDeviceObject->AlignmentRequirement) {

            VolumeDeviceObject->AlignmentRequirement =
                TargetDeviceObject->AlignmentRequirement;
        }

        if (DiskGeometry.BytesPerSector - 1 >
                VolumeDeviceObject->AlignmentRequirement) {
            VolumeDeviceObject->AlignmentRequirement =
                DiskGeometry.BytesPerSector - 1;
            TargetDeviceObject->AlignmentRequirement =
                DiskGeometry.BytesPerSector - 1;
        }
*/
        (IoStackLocation->Parameters.MountVolume.Vpb)->DeviceObject =
            VolumeDeviceObject;
        Vpb = IoStackLocation->Parameters.MountVolume.Vpb;

        Vcb = (PEXT2_VCB) VolumeDeviceObject->DeviceExtension;

        RtlZeroMemory(Vcb, sizeof(EXT2_VCB));
        Vcb->Identifier.Type = EXT2VCB;
        Vcb->Identifier.Size = sizeof(EXT2_VCB);
        Vcb->TargetDeviceObject = TargetDeviceObject;
        Vcb->DiskGeometry = DiskGeometry;
        InitializeListHead(&Vcb->Next);

        /* The device could have been reset just before: read it anyway, or
           Windows would mount the volume as an unknown one (RAW). */
        Status = Ext2LoadSuper(Vcb, TRUE, &Ext2Sb);
        if (!NT_SUCCESS(Status)) {
            Vcb = NULL;
            Status = STATUS_UNRECOGNIZED_VOLUME;
            __leave;
        }
        ASSERT (NULL != Ext2Sb);

        /* check Linux Ext2/Ext3 volume magic */
        if (Ext2Sb->s_magic == EXT2_SUPER_MAGIC) {
            DEBUG(DL_INF, ( "Volume of ext2 file system is found.\n"));
        } else  {
            Status = STATUS_UNRECOGNIZED_VOLUME;
            Vcb = NULL;
            __leave;
        }

        DEBUG(DL_DBG, ("Ext2MountVolume: DevObject=%p Vcb=%p\n", VolumeDeviceObject, Vcb));

        /* initialize Vcb structure */
        Status = Ext2InitializeVcb( IrpContext, Vcb, Ext2Sb,
                                    TargetDeviceObject,
                                    VolumeDeviceObject, Vpb);

        if (NT_SUCCESS(Status))  {

            PLIST_ENTRY List;

            ExAcquireResourceExclusiveLite(&(Ext2Global->Resource), TRUE);
            GlobalDataResourceAcquired = TRUE;

            for (List = Ext2Global->VcbList.Flink;
                    List != &Ext2Global->VcbList;
                    List = List->Flink) {

                OldVcb = CONTAINING_RECORD(List, EXT2_VCB, Next);
                OldVpb = OldVcb->Vpb;

                /* in case we are already in the queue, should not happen */
                if (OldVpb == Vpb) {
                    continue;
                }

                if ( (OldVpb->SerialNumber == Vpb->SerialNumber) &&
                        (!IsMounted(OldVcb)) && (IsFlagOn(OldVcb->Flags, VCB_NEW_VPB)) &&
                        (OldVpb->RealDevice == TargetDeviceObject) &&
                        (OldVpb->VolumeLabelLength == Vpb->VolumeLabelLength) &&
                        (RtlEqualMemory(&OldVpb->VolumeLabel[0],
                                        &Vpb->VolumeLabel[0],
                                        Vpb->VolumeLabelLength)) &&
                        (RtlEqualMemory(&OldVcb->SuperBlock->s_uuid[0],
                                        &Vcb->SuperBlock->s_uuid[0], 16)) ) {
                    ClearFlag(OldVcb->Flags, VCB_MOUNTED);
                }
            }

            if (!ext4_superblock_csum_verify(&Vcb->sb, Ext2Sb)) {
                DEBUG(DL_ERR, ( "Found ext4 filesystem with invalid superblock checksum. Run e2fsck?\n"));
            }

            /* update fs mount time. It is written later, with other changes. */
            Vcb->PreviousMountTime = Vcb->SuperBlock->s_mtime;
            KeQuerySystemTime(&SysTime);
            Ext2TimeToSecondsSince1970(&SysTime, &LinuxTime.LowPart, &LinuxTime.HighPart);
            Vcb->SuperBlock->s_mtime = LinuxTime.LowPart;
            Vcb->SuperBlock->s_mtime_hi = (UCHAR)LinuxTime.HighPart;

            SetLongFlag(Vcb->Flags, VCB_MOUNTED);
            SetFlag(Vcb->Vpb->Flags, VPB_MOUNTED);
            Vcb->Luks = Luks;
            if (Luks) {
                Ext2LuksMounted(Luks);
                Luks = NULL;
            }
            Ext2InsertVcb(Vcb);

            if (IsFlagOn(Vcb->Flags, VCB_NEEDS_REPAIR)) {
                Ext2LogDamage(Vcb);
            }
            Vcb = NULL;
            Vpb = NULL;
            ObDereferenceObject(MountDeviceObject);

        } else {

            Vcb = NULL;
        }

    } __finally {

        if (GlobalDataResourceAcquired) {
            ExReleaseResourceLite(&Ext2Global->Resource);
        }

        if (!NT_SUCCESS(Status)) {

            if (!NT_SUCCESS(Status)) {
                if ( Vpb != NULL ) {
                    Vpb->DeviceObject = NULL;
                }
            }

            if (Vcb) {
                Ext2DestroyVcb(Vcb);
            } else {
                if (Ext2Sb) {
                    Ext2FreePool(Ext2Sb, EXT2_SB_MAGIC);
                }
                if (VolumeDeviceObject) {
                    IoDeleteDevice(VolumeDeviceObject);
                    DEC_MEM_COUNT(PS_VCB, VolumeDeviceObject, sizeof(EXT2_VCB));
                }
            }
        }

        if (Luks) {
            Ext2LuksDereference(Luks);
        }

        if (!IrpContext->ExceptionInProgress) {
            Ext2CompleteIrpContext(IrpContext,  Status);
        }
    }

    return Status;
}

VOID
Ext2VerifyVcb (IN PEXT2_IRP_CONTEXT IrpContext,
               IN PEXT2_VCB         Vcb )
{
    NTSTATUS                Status = STATUS_SUCCESS;

    BOOLEAN                 bVerify = FALSE;
    ULONG                   ChangeCount = 0;
    ULONG                   dwBytes;

    PIRP                    Irp;
    PEXTENDED_IO_STACK_LOCATION      IrpSp;

    __try {

        ASSERT(IrpContext != NULL);

        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        Irp = IrpContext->Irp;
        IrpSp = (PEXTENDED_IO_STACK_LOCATION)IoGetCurrentIrpStackLocation(Irp);

        bVerify = IsFlagOn(Vcb->Vpb->RealDevice->Flags, DO_VERIFY_VOLUME);

        if ( (IsFlagOn(Vcb->Flags, VCB_REMOVABLE_MEDIA) ||
                IsFlagOn(Vcb->Flags, VCB_FLOPPY_DISK)) && !bVerify ) {

            dwBytes = sizeof(ULONG);
            Status = Ext2DiskIoControl(
                         Vcb->TargetDeviceObject,
                         IOCTL_DISK_CHECK_VERIFY,
                         NULL,
                         0,
                         &ChangeCount,
                         &dwBytes );

            if ( STATUS_VERIFY_REQUIRED == Status ||
                    STATUS_DEVICE_NOT_READY == Status ||
                    STATUS_NO_MEDIA_IN_DEVICE == Status ||
                    (NT_SUCCESS(Status) &&
                     (ChangeCount != Vcb->ChangeCount))) {

                KIRQL Irql;

                IoAcquireVpbSpinLock(&Irql);
                if (Vcb->Vpb == Vcb->Vpb->RealDevice->Vpb) {
                    SetFlag(Vcb->Vpb->RealDevice->Flags, DO_VERIFY_VOLUME);
                }
                IoReleaseVpbSpinLock(Irql);

            } else {

                if (!NT_SUCCESS(Status)) {
                    Ext2NormalizeAndRaiseStatus(IrpContext, Status);
                }
            }
        }

        if ( IsFlagOn(Vcb->Vpb->RealDevice->Flags, DO_VERIFY_VOLUME)) {
            IoSetHardErrorOrVerifyDevice( Irp, Vcb->Vpb->RealDevice );
            Ext2NormalizeAndRaiseStatus ( IrpContext,
                                          STATUS_VERIFY_REQUIRED );
        }

        if (IsMounted(Vcb)) {

            if ( (IrpContext->MajorFunction == IRP_MJ_WRITE) ||
                    (IrpContext->MajorFunction == IRP_MJ_SET_INFORMATION) ||
                    (IrpContext->MajorFunction == IRP_MJ_SET_EA) ||
                    (IrpContext->MajorFunction == IRP_MJ_FLUSH_BUFFERS) ||
                    (IrpContext->MajorFunction == IRP_MJ_SET_VOLUME_INFORMATION) ||
                    (IrpContext->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL &&
                     IrpContext->MinorFunction == IRP_MN_USER_FS_REQUEST &&
                     IrpSp->Parameters.FileSystemControl.FsControlCode ==
                     FSCTL_MARK_VOLUME_DIRTY)) {

                if (IsFlagOn(Vcb->Flags, VCB_WRITE_PROTECTED)) {

                    KIRQL Irql;

                    IoAcquireVpbSpinLock(&Irql);
                    if (Vcb->Vpb == Vcb->Vpb->RealDevice->Vpb) {
                        SetFlag (Vcb->Vpb->RealDevice->Flags, DO_VERIFY_VOLUME);
                    }
                    IoReleaseVpbSpinLock(Irql);

                    IoSetHardErrorOrVerifyDevice( Irp, Vcb->Vpb->RealDevice );

                    Ext2RaiseStatus(IrpContext, STATUS_MEDIA_WRITE_PROTECTED);
                }
            }
        }

    } __finally {

    }

}

/* Acquire Vcb->MainResource when no commit is in progress. Returns TRUE if
   Vcb->Journal.Lock was acquired too, to be released by the caller. */
static BOOLEAN
Ext2LockVcbAfterCommit (IN PEXT2_VCB Vcb)
{
    ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);

    if (!IsVcbJournaling(Vcb)) {
        return FALSE;
    }

    /* don't wait with the Vcb lock held, or it could deadlock */
    while (!ExAcquireResourceExclusiveLite(&Vcb->Journal.Lock, FALSE)) {
        ExReleaseResourceLite(&Vcb->MainResource);
        ExAcquireResourceExclusiveLite(&Vcb->Journal.Lock, TRUE);
        ExReleaseResourceLite(&Vcb->Journal.Lock);
        ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
    }

    return TRUE;
}

NTSTATUS
Ext2VerifyVolume (IN PEXT2_IRP_CONTEXT IrpContext)
{
    PDEVICE_OBJECT          DeviceObject;
    NTSTATUS                Status = STATUS_UNSUCCESSFUL;
    PEXT2_SUPER_BLOCK       ext2_sb = NULL;
    PEXT2_VCB               Vcb = NULL;
    BOOLEAN                 VcbResourceAcquired = FALSE;
    BOOLEAN                 JournalLocked = FALSE;
    BOOLEAN                 TrimSuspended = FALSE;
    ULONG                   ChangeCount = 0;
    PDEVICE_OBJECT          RealDevice;

    __try {

        ASSERT(IrpContext != NULL);
        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;
        //
        // This request is not allowed on the main device object
        //
        if (IsExt2FsDevice(DeviceObject)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        ASSERT(Vcb != NULL);
        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

        /* If the verify fails, the system mounts the volume again at once. The
           new Vcb must not recover the journal during a commit of this one, or
           allocate the blocks that this one is trimming. */
        Ext2TrimSuspend(Vcb);
        TrimSuspended = TRUE;
        JournalLocked = Ext2LockVcbAfterCommit(Vcb);
        VcbResourceAcquired = TRUE;

        if (JournalLocked) {
            Ext2JournalWaitForData(Vcb);
        }

        /* the flag is set on the real device, there can be filters above it */
        RealDevice = Vcb->Vpb->RealDevice;

        if (!FlagOn(RealDevice->Flags, DO_VERIFY_VOLUME)) {
            Status = STATUS_SUCCESS;
            __leave;
        }

        if (!IsMounted(Vcb)) {
            Status = STATUS_WRONG_VOLUME;
            __leave;
        }

        Status = Ext2CheckMedia(Vcb->TargetDeviceObject, &ChangeCount);

        if (NT_SUCCESS(Status)) {
            Status = Ext2LoadSuper(Vcb, TRUE, &ext2_sb);
        }

        /* If the media was taken out, it could have been changed elsewhere
           before it came back. The cached metadata must not be used or written
           then, so it's mounted again like another volume. */
        /* After a failed commit, the volume can only be used again when a new Vcb
           has recovered the journal. */
        if (!(JournalLocked && Vcb->Journal.State == EXT2_JOURNAL_ABORTED) &&
                NT_SUCCESS(Status) && ChangeCount == Vcb->ChangeCount &&
                (ext2_sb->s_magic == EXT2_SUPER_MAGIC) &&
                (memcmp(ext2_sb->s_uuid, SUPER_BLOCK->s_uuid, 16) == 0) &&
                (memcmp(ext2_sb->s_volume_name, SUPER_BLOCK->s_volume_name, 16) ==0)) {

            ClearFlag(RealDevice->Flags, DO_VERIFY_VOLUME);

            if (Ext2IsMediaWriteProtected(IrpContext, Vcb->TargetDeviceObject)) {
                SetLongFlag(Vcb->Flags, VCB_WRITE_PROTECTED);
            } else {
                ClearLongFlag(Vcb->Flags, VCB_WRITE_PROTECTED);
            }

            DEBUG(DL_INF, ( "Ext2VerifyVolume: Volume verify succeeded.\n"));

        } else {

            Status = STATUS_WRONG_VOLUME;

            /* files still opened must not be written to the new media */
            SetLongFlag(Vcb->Flags, VCB_DEVICE_REMOVED);

            /* The Vcb can't write any more. The purge needs the Fcb locks, that
               can be held by a thread waiting for Journal.Lock. */
            if (JournalLocked) {
                ExReleaseResourceLite(&Vcb->Journal.Lock);
                JournalLocked = FALSE;
            }
            Ext2StopWrites(Vcb);

            /* the device gets a new vpb, keep the old one until the Vcb is
               destroyed */
            if (!IsFlagOn(Vcb->Flags, VCB_NEW_VPB)) {
                Ext2SetVpbFlag(Vcb->Vpb, VPB_PERSISTENT);
                Vcb->Vpb2 = Vcb->Vpb;
                SetLongFlag(Vcb->Flags, VCB_NEW_VPB);
            }

            SetLongFlag(Vcb->Flags, VCB_DISMOUNT_PENDING);
            ClearFlag(RealDevice->Flags, DO_VERIFY_VOLUME);

            DEBUG(DL_INF, ( "Ext2VerifyVolume: Volume verify failed.\n"));
        }

    } __finally {

        if (ext2_sb)
            Ext2FreePool(ext2_sb, EXT2_SB_MAGIC);

        if (JournalLocked) {
            ExReleaseResourceLite(&Vcb->Journal.Lock);
        }

        if (TrimSuspended) {
            Ext2TrimResume(Vcb);
        }

        if (VcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }

        if (!IrpContext->ExceptionInProgress) {
            Ext2CompleteIrpContext(IrpContext,  Status);
        }
    }

    return Status;
}

NTSTATUS
Ext2IsVolumeMounted (IN PEXT2_IRP_CONTEXT IrpContext)
{
    PDEVICE_OBJECT      DeviceObject;
    PEXT2_VCB           Vcb = 0;
    NTSTATUS            Status = STATUS_SUCCESS;

    ASSERT(IrpContext);

    ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
           (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

    DeviceObject = IrpContext->DeviceObject;

    Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;

    ASSERT(IsMounted(Vcb));

    Ext2VerifyVcb (IrpContext, Vcb);

    Ext2CompleteIrpContext(IrpContext,  Status);

    return Status;
}

NTSTATUS
Ext2DismountVolume (IN PEXT2_IRP_CONTEXT IrpContext)
{
    PDEVICE_OBJECT  DeviceObject;
    NTSTATUS        Status = STATUS_UNSUCCESSFUL;
    PEXT2_VCB       Vcb = NULL;
    BOOLEAN         VcbResourceAcquired = FALSE;

    __try {

        ASSERT(IrpContext != NULL);

        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;

        //
        // This request is not allowed on the main device object
        //
        if (IsExt2FsDevice(DeviceObject)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;

        ASSERT(Vcb != NULL);

        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

        ASSERT(IsMounted(Vcb));

        ExAcquireResourceExclusiveLite(
            &Vcb->MainResource,
            TRUE );

        VcbResourceAcquired = TRUE;

        if ( IsFlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING)) {
            Status = STATUS_VOLUME_DISMOUNTED;
            __leave;
        }

        Ext2FlushFiles(IrpContext, Vcb, FALSE);
        Ext2FlushVolume(IrpContext, Vcb, FALSE);

        ExReleaseResourceLite(&Vcb->MainResource);
        VcbResourceAcquired = FALSE;

        Ext2JournalSync(Vcb, FALSE);
        Ext2TrimFinish(Vcb);
        Ext2RefuseWrites(Vcb);
        Ext2PurgeVolume(Vcb, TRUE);
        Ext2JournalSync(Vcb, TRUE);
        Ext2StopWrites(Vcb);
        Ext2CheckDismount(IrpContext, Vcb, TRUE);
        Ext2CryptForgetKeys(Vcb, NULL);

        DEBUG(DL_INF, ( "Ext2Dismount: Volume dismount pending.\n"));
        Status = STATUS_SUCCESS;

    } __finally {

        if (VcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }

        if (!IrpContext->ExceptionInProgress) {
            Ext2CompleteIrpContext(IrpContext,  Status);
        }
    }

    return Status;
}

BOOLEAN
Ext2CheckDismount (
    IN PEXT2_IRP_CONTEXT IrpContext,
    IN PEXT2_VCB         Vcb,
    IN BOOLEAN           bForce   )
{
    KIRQL   Irql;
    PVPB    Vpb = Vcb->Vpb, NewVpb = NULL;
    BOOLEAN bDeleted = FALSE, bTearDown = FALSE, bSwapVpb = FALSE;
    BOOLEAN bJournalLocked = FALSE;
    ULONG   UnCleanCount = 0;

    NewVpb = Ext2AllocatePool(NonPagedPool, VPB_SIZE, TAG_VPB);
    if (NewVpb == NULL) {
        DEBUG(DL_ERR, ( "Ex2CheckDismount: failed to allocate NewVpb.\n"));
        /* still mounted */
        ClearLongFlag(Vcb->Flags, VCB_DISMOUNTING | VCB_WRITES_STOPPED);
        return FALSE;
    }
    DEBUG(DL_DBG, ("Ext2CheckDismount: NewVpb allocated: %p\n", NewVpb));
    INC_MEM_COUNT(PS_VPB, NewVpb, sizeof(VPB));
    memset(NewVpb, '_', VPB_SIZE);
    RtlZeroMemory(NewVpb, sizeof(VPB));

    /* another Vcb could allocate the blocks that are being trimmed */
    Ext2TrimSuspend(Vcb);

    ExAcquireResourceExclusiveLite(
        &Ext2Global->Resource, TRUE );

    /* another Vcb could use the disk afterwards */
    bJournalLocked = Ext2LockVcbAfterCommit(Vcb);

    if (IrpContext && 
        IrpContext->MajorFunction == IRP_MJ_CREATE &&
        IrpContext->RealDevice == Vcb->RealDevice) {
        UnCleanCount = 2;
    } else {
        UnCleanCount = 1;
    }

    IoAcquireVpbSpinLock (&Irql);

    DEBUG(DL_DBG, ("Ext2CheckDismount: Vpb %p ioctl=%d Device %p\n",
                   Vpb, Vpb->ReferenceCount, Vpb->RealDevice));

    if (IsFlagOn(Vcb->Flags, VCB_BEING_CLOSED)) {

        /* another thread is already closing this volume */

    } else if (Vpb->ReferenceCount <= UnCleanCount) {

        if (!IsFlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING)) {

            if ((Vcb->RealDevice != Vpb->RealDevice) &&
                    (Vcb->RealDevice->Vpb == Vpb)) {
                SetFlag(Vcb->RealDevice->Flags, DO_DEVICE_INITIALIZING);
            }

            SetLongFlag(Vcb->Flags, VCB_DISMOUNT_PENDING);
        }

        /* The next mount must not use this Vpb: it still leads to our device,
           and the stream file has to be closed by us, not by the file system
           which is mounted next. */
        bSwapVpb = TRUE;
        ClearFlag(Vpb->Flags, VPB_LOCKED);
        SetLongFlag(Vcb->Flags, VCB_BEING_CLOSED);
        bTearDown = TRUE;

    } else if (bForce) {

        /* the files that are still open must not be written any more */
        SetLongFlag(Vcb->Flags, VCB_DISMOUNT_PENDING);
        bSwapVpb = TRUE;
    }

    if (bSwapVpb) {

        DEBUG(DL_DBG, ( "Ext2CheckDismount: New/Old Vpb %p/%p Realdevice = %p\n",
                        NewVpb, Vcb->Vpb, Vpb->RealDevice));

        ClearFlag(Vpb->Flags, VPB_MOUNTED);
        ClearLongFlag(Vcb->Flags, VCB_MOUNTED);

        if (!IsFlagOn(Vcb->Flags, VCB_NEW_VPB)) {

            /* keep the vpb, we'll free it with the Vcb */
            SetFlag(Vpb->Flags, VPB_PERSISTENT);
            Vcb->Vpb2 = Vpb;
            SetLongFlag(Vcb->Flags, VCB_NEW_VPB);

            if (Vpb->RealDevice->Vpb == Vpb) {
                NewVpb->Type = IO_TYPE_VPB;
                NewVpb->Size = sizeof(VPB);
                NewVpb->Flags = Vpb->Flags & VPB_REMOVE_PENDING;
                NewVpb->RealDevice = Vpb->RealDevice;
                NewVpb->RealDevice->Vpb = NewVpb;
                NewVpb = NULL;
            }
        }
    }

    IoReleaseVpbSpinLock(Irql);

    /* nothing is trimmed any more if the volume was dismounted */
    Ext2TrimResume(Vcb);

    if (bJournalLocked) {
        ExReleaseResourceLite(&Vcb->Journal.Lock);
    }
    ExReleaseResourceLite(&Vcb->MainResource);
    ExReleaseResourceLite(&Ext2Global->Resource);

    if (bTearDown) {

        DEBUG(DL_DBG, ( "Ext2CheckDismount: Tearing vcb %p ...\n", Vcb));
        Ext2TearDownStream(Vcb);

        /* the Vcb can be freed only when nothing refers to it any more */
        ExAcquireResourceExclusiveLite(&Ext2Global->Resource, TRUE);
        ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);

        IoAcquireVpbSpinLock(&Irql);
        if (0 == Vpb->ReferenceCount && 0 == Vcb->ReferenceCount) {
            bDeleted = TRUE;
            Vpb->DeviceObject = NULL;
        } else {
            ClearLongFlag(Vcb->Flags, VCB_BEING_CLOSED);
        }
        IoReleaseVpbSpinLock(Irql);

        if (bDeleted) {
            Ext2RemoveVcb(Vcb);
        }

        ExReleaseResourceLite(&Vcb->MainResource);
        ExReleaseResourceLite(&Ext2Global->Resource);
    }

    if (bDeleted) {
        DEBUG(DL_DBG, ( "Ext2CheckDismount: Deleting vcb %p ...\n", Vcb));
        Ext2DestroyVcb(Vcb);
    } else {
        /* the reaper frees the unused Fcbs, then the Vcb */
        KeSetEvent(&Ext2Global->FcbReaper.Wait, 0, FALSE);
    }

    if (NewVpb != NULL) {
        DEBUG(DL_DBG, ( "Ext2CheckDismount: freeing new Vpb %p\n", NewVpb));
        Ext2FreePool(NewVpb, TAG_VPB);
        DEC_MEM_COUNT(PS_VPB, NewVpb, sizeof(VPB));
    }

    return bDeleted;
}

/* Set Flag and wait for the writes in progress. They check it after they have
   acquired the locks of the file. The locks are the same as in Ext2PurgeVolume. */
static VOID
Ext2SetWriteBarrier (IN PEXT2_VCB Vcb, IN ULONG Flag)
{
    PLIST_ENTRY     Link;
    PEXT2_FCB       Fcb;

    ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
    SetLongFlag(Vcb->Flags, Flag);

    ExAcquireResourceExclusiveLite(&Vcb->FcbLock, TRUE);
    for (Link = Vcb->FcbList.Flink; Link != &Vcb->FcbList; Link = Link->Flink) {
        Fcb = CONTAINING_RECORD(Link, EXT2_FCB, Next);
        ExAcquireResourceExclusiveLite(&Fcb->MainResource, TRUE);
        ExAcquireResourceExclusiveLite(&Fcb->PagingIoResource, TRUE);
        /* FsRtlCopyWrite writes to the cache without asking this driver */
        Fcb->Header.IsFastIoPossible = FastIoIsNotPossible;
        ExReleaseResourceLite(&Fcb->PagingIoResource);
        ExReleaseResourceLite(&Fcb->MainResource);
    }
    ExReleaseResourceLite(&Vcb->FcbLock);

    ExReleaseResourceLite(&Vcb->MainResource);
}

/* The volume is going to be dismounted: refuse new data and new changes, before
   the cache is flushed for the last time. */
VOID
Ext2RefuseWrites (IN PEXT2_VCB Vcb)
{
    Ext2SetWriteBarrier(Vcb, VCB_DISMOUNTING);
}

/* Before the disk is given back: refuse all the writes, also those of the cache
   and of mapped files. */
VOID
Ext2StopWrites (IN PEXT2_VCB Vcb)
{
    Ext2SetWriteBarrier(Vcb, VCB_DISMOUNTING | VCB_WRITES_STOPPED);

    /* what was changed since the last flush can't be written any more */
    Ext2PurgeVolume(Vcb, FALSE);
}

NTSTATUS
Ext2PurgeVolume (IN PEXT2_VCB Vcb,
                 IN BOOLEAN  FlushBeforePurge )
{
    PEXT2_FCB       Fcb;
    LIST_ENTRY      List, *Next;

    BOOLEAN         VcbResourceAcquired = FALSE;
    BOOLEAN         FcbResourceAcquired = FALSE;
    BOOLEAN         gdResourceAcquired = FALSE;
    ULONG           Tries = 0;

    __try {

        ASSERT(Vcb != NULL);
        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

        ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
        VcbResourceAcquired = TRUE;

        if (IsVcbReadOnly(Vcb)) {
            FlushBeforePurge = FALSE;
        }

        InitializeListHead(&List);

        ExAcquireResourceExclusiveLite(&Vcb->FcbLock, TRUE);
        FcbResourceAcquired = TRUE;

        while (!IsListEmpty(&Vcb->FcbList)) {

            Next = RemoveHeadList(&Vcb->FcbList);
            Fcb = CONTAINING_RECORD(Next, EXT2_FCB, Next);

            DEBUG(DL_INF, ( "Ext2PurgeVolume: %wZ refercount=%xh\n",
                            &Fcb->Mcb->FullName, Fcb->ReferenceCount));
            InsertTailList(&List, &Fcb->Next);
        }

        while (!IsListEmpty(&List)) {

            Next = RemoveHeadList(&List);
            Fcb = CONTAINING_RECORD(Next, EXT2_FCB, Next);

            if (ExAcquireResourceExclusiveLite(
                        &Fcb->MainResource,
                        TRUE )) {

                Ext2PurgeFile(Fcb, FlushBeforePurge);

                if (Fcb->ReferenceCount <= 1) {
                    Fcb->TsDrop.QuadPart = 0;
                    InsertHeadList(&Vcb->FcbList, &Fcb->Next);
                } else {
                    InsertTailList(&Vcb->FcbList, &Fcb->Next);
                }
                ExReleaseResourceLite(&Fcb->MainResource);
            }
        }

        if (FcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->FcbLock);
            FcbResourceAcquired = FALSE;
        }

        /* CcPurgeCacheSection waits until no block is pinned. A thread which has
           pinned one, and needs a group desc block, would wait for s_gd_lock
           forever: so keep the locks only when no block is in use. BhPinLock
           stops new ones. */
        while (TRUE) {

            ExAcquireResourceExclusiveLite(&Vcb->BhPinLock, TRUE);
            ExAcquireResourceExclusiveLite(&Vcb->sbi.s_gd_lock, TRUE);
            gdResourceAcquired = TRUE;

            /* discard buffer_headers for group_desc */
            Ext2DropBH(Vcb);

            if (NULL == rb_first(&Vcb->bd.bd_bh_root)) {
                break;
            }

            ExReleaseResourceLite(&Vcb->sbi.s_gd_lock);
            ExReleaseResourceLite(&Vcb->BhPinLock);
            gdResourceAcquired = FALSE;

            if (++Tries > 3000) { /* 30 seconds */
                DEBUG(DL_ERR, ( "Ext2PurgeVolume: blocks still in use, not purged.\n"));
                __leave;
            }
            Ext2Sleep(10);
        }

        if (FlushBeforePurge) {
            ExAcquireSharedStarveExclusive(&Vcb->PagingIoResource, TRUE);
            ExReleaseResourceLite(&Vcb->PagingIoResource);

            CcFlushCache(&Vcb->SectionObject, NULL, 0, NULL);
        }

        if (Vcb->SectionObject.ImageSectionObject) {
            MmFlushImageSection(&Vcb->SectionObject, MmFlushForWrite);
        }

        if (Vcb->SectionObject.DataSectionObject) {
            CcPurgeCacheSection(&Vcb->SectionObject, NULL, 0, FALSE);
        }

        DEBUG(DL_INF, ( "Ext2PurgeVolume: Volume flushed and purged.\n"));

    } __finally {

        if (gdResourceAcquired) {
            ExReleaseResourceLite(&Vcb->sbi.s_gd_lock);
            ExReleaseResourceLite(&Vcb->BhPinLock);
        }

        if (FcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->FcbLock);
        }

        if (VcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS
Ext2PurgeFile ( IN PEXT2_FCB Fcb,
                IN BOOLEAN  FlushBeforePurge )
{
    IO_STATUS_BLOCK    IoStatus = {0};

    ASSERT(Fcb != NULL);

    ASSERT((Fcb->Identifier.Type == EXT2FCB) &&
           (Fcb->Identifier.Size == sizeof(EXT2_FCB)));

    if (!IsVcbReadOnly(Fcb->Vcb) && FlushBeforePurge) {
        DEBUG(DL_INF, ( "Ext2PurgeFile: CcFlushCache on %wZ.\n",
                        &Fcb->Mcb->FullName));
        ExAcquireSharedStarveExclusive(&Fcb->PagingIoResource, TRUE);
        ExReleaseResourceLite(&Fcb->PagingIoResource);
        CcFlushCache(&Fcb->SectionObject, NULL, 0, &IoStatus);
        ClearFlag(Fcb->Flags, FCB_FILE_MODIFIED);

        /* what could not be written is thrown away below */
        if (!NT_SUCCESS(IoStatus.Status) &&
            !IsFlagOn(Fcb->Flags, FCB_DELETE_PENDING)) {
            Ext2ReportLostWrite(Fcb->Vcb, Fcb, IoStatus.Status);
        }
    }

    if (Fcb->SectionObject.ImageSectionObject) {
        DEBUG(DL_INF, ( "Ext2PurgeFile: MmFlushImageSection on %wZ.\n",
                        &Fcb->Mcb->FullName));
        MmFlushImageSection(&Fcb->SectionObject, MmFlushForWrite);
    }

    if (Fcb->SectionObject.DataSectionObject) {
        DEBUG(DL_INF, ( "Ext2PurgeFile: CcPurgeCacheSection on %wZ.\n",
                        &Fcb->Mcb->FullName));
        CcPurgeCacheSection(&Fcb->SectionObject, NULL, 0, FALSE);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
Ext2FileSystemControl (IN PEXT2_IRP_CONTEXT IrpContext)
{
    NTSTATUS    Status;

    ASSERT(IrpContext);

    ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
           (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

    switch (IrpContext->MinorFunction) {

    case IRP_MN_KERNEL_CALL:
        Ext2StudyPrint("KERNEL-CALL", 0, 0, NULL);
    case IRP_MN_USER_FS_REQUEST:
        Status = Ext2UserFsRequest(IrpContext);
        break;

    case IRP_MN_MOUNT_VOLUME:
        Status = Ext2MountVolume(IrpContext);
        break;

    case IRP_MN_VERIFY_VOLUME:
        Status = Ext2VerifyVolume(IrpContext);
        break;

    default:

        DEBUG(DL_DBG, ( "Ext2FilsSystemControl: Invalid Device Request.\n"));
        Status = STATUS_INVALID_DEVICE_REQUEST;
        Ext2CompleteIrpContext(IrpContext,  Status);
    }

    return Status;
}
