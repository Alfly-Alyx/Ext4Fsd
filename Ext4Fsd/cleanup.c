/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             cleanup.c
 * PROGRAMMER:       Matt Wu <mattwu@163.com>
 * HOMEPAGE:         http://www.ext2fsd.com
 * UPDATE HISTORY:
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

static VOID
Ext2DeleteAndNotify (
    IN PEXT2_IRP_CONTEXT IrpContext,
    IN PEXT2_VCB         Vcb,
    IN PEXT2_FCB         Fcb,
    IN PEXT2_MCB         Mcb
)
{
    PEXT2_MCB   Holder = Mcb;

    Mcb = Ext2GetNameToDelete(Vcb, Holder);
    if (Mcb != Holder) {
        /* the file lives on with another name */
        if (Fcb) {
            ClearLongFlag(Fcb->Flags, FCB_DELETE_PENDING);
        }
        Fcb = NULL;
    }

    if (NT_SUCCESS(Ext2DeleteFile(IrpContext, Vcb, Fcb, Mcb))) {
        Ext2NotifyReportChange( IrpContext, Vcb, Mcb,
                                IsMcbDirectory(Mcb) ?
                                FILE_NOTIFY_CHANGE_DIR_NAME :
                                FILE_NOTIFY_CHANGE_FILE_NAME,
                                FILE_ACTION_REMOVED );
    }

    Ext2DerefMcb(Mcb);
}

NTSTATUS
Ext2Cleanup (IN PEXT2_IRP_CONTEXT IrpContext)
{
    PDEVICE_OBJECT  DeviceObject;
    NTSTATUS        Status = STATUS_SUCCESS;
    PEXT2_VCB       Vcb = NULL;
    PFILE_OBJECT    FileObject;
    PEXT2_FCB       Fcb = NULL;
    PEXT2_CCB       Ccb = NULL;
    PIRP            Irp = NULL;
    PEXT2_MCB       Mcb = NULL;

    BOOLEAN         VcbResourceAcquired = FALSE;
    BOOLEAN         FcbResourceAcquired = FALSE;
    BOOLEAN         FcbPagingIoResourceAcquired = FALSE;
    BOOLEAN         SymLinkDelete = FALSE;
    BOOLEAN         FileDelete = FALSE;
    BOOLEAN         JournalAcquired = FALSE;

    __try {

        ASSERT(IrpContext != NULL);
        ASSERT((IrpContext->Identifier.Type == EXT2ICX) &&
               (IrpContext->Identifier.Size == sizeof(EXT2_IRP_CONTEXT)));

        DeviceObject = IrpContext->DeviceObject;
        if (IsExt2FsDevice(DeviceObject))  {
            Ext2ResizeCleanup(IrpContext->FileObject);
            Status = STATUS_SUCCESS;
            __leave;
        }

        Irp = IrpContext->Irp;
        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        ASSERT(Vcb != NULL);
        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));

        if (!IsVcbInited(Vcb)) {
            Status = STATUS_SUCCESS;
            __leave;
        }

        FileObject = IrpContext->FileObject;
        Fcb = (PEXT2_FCB) FileObject->FsContext;
        if (!Fcb || (Fcb->Identifier.Type != EXT2VCB &&
                     Fcb->Identifier.Type != EXT2FCB)) {
            Status = STATUS_SUCCESS;
            __leave;
        }
        Mcb = Fcb->Mcb;
        Ccb = (PEXT2_CCB) FileObject->FsContext2;

        if (IsFlagOn(FileObject->Flags, FO_CLEANUP_COMPLETE)) {
            Status = STATUS_SUCCESS;
            __leave;
        }

        if (Fcb->Identifier.Type == EXT2VCB) {

            ExAcquireResourceExclusiveLite(
                    &Vcb->MainResource, TRUE);
            VcbResourceAcquired = TRUE;

            if (FlagOn(Vcb->Flags, VCB_VOLUME_LOCKED) &&
                Vcb->LockFile == FileObject ){

                ClearFlag(Vcb->Flags, VCB_VOLUME_LOCKED);
                Vcb->LockFile = NULL;
                if (!IsFlagOn(Vcb->Flags, VCB_LOCK_KEPT)) {
                    Ext2ClearVpbFlag(Vcb->Vpb, VPB_LOCKED);
                }
            }

            if (Ccb) {
                Ext2DerefXcb(&Vcb->OpenHandleCount);
                Ext2DerefXcb(&Vcb->OpenVolumeCount);
            }

            IoRemoveShareAccess(FileObject, &Vcb->ShareAccess);

            /* it was dismounted by this handle, others can mount it now. The
               file object keeps the Vcb. */
            if (IsFlagOn(Vcb->Flags, VCB_LOCK_KEPT) &&
                !IsFlagOn(Vcb->Flags, VCB_VOLUME_LOCKED)) {
                ExReleaseResourceLite(&Vcb->MainResource);
                VcbResourceAcquired = FALSE;
                Ext2CheckDismount(IrpContext, Vcb, TRUE);
            }

            Status = STATUS_SUCCESS;
            __leave;
        }

        ASSERT((Fcb->Identifier.Type == EXT2FCB) &&
               (Fcb->Identifier.Size == sizeof(EXT2_FCB)));

        if (IsVcbUsingJournalLock(Vcb)) {
            Ext2JournalBegin(Vcb, 0, !IrpContext->IsTopLevel);
            JournalAcquired = TRUE;
        }

        FcbResourceAcquired =
            ExAcquireResourceExclusiveLite(
                &Fcb->MainResource,
                TRUE
            );

        if (IsFlagOn(FileObject->Flags, FO_CLEANUP_COMPLETE)) {
            if (IsFlagOn(FileObject->Flags, FO_FILE_MODIFIED) &&
                    IsFlagOn(Vcb->Flags, VCB_FLOPPY_DISK) &&
                    !IsVcbReadOnly(Vcb) ) {
                Status = Ext2FlushFile(IrpContext, Fcb, Ccb);
            }
            __leave;
        }

        if (Ccb == NULL) {
            Status = STATUS_SUCCESS;
            __leave;
        }

        /* The volume was dismounted while this handle was open, and another Vcb
           can use the disk: nothing may be changed with the old metadata. Nor
           while resize2fs has locked the volume, which allows open directories. */
        if (!IsMounted(Vcb) ||
            (IsDirectory(Fcb) && FlagOn(Vcb->Flags, VCB_VOLUME_LOCKED))) {
            ClearFlag(Ccb->Flags, CCB_DELETE_ON_CLOSE);
            SetFlag(Ccb->Flags, CCB_LAST_WRITE_UPDATED);
            ClearLongFlag(Fcb->Flags, FCB_DELETE_PENDING | FCB_ALLOC_IN_CREATE |
                                      FCB_ALLOC_IN_SETINFO);
        }

        if (IsDirectory(Fcb)) {
            if (IsFlagOn(Ccb->Flags, CCB_DELETE_ON_CLOSE) && !Ccb->SymLink)  {
                SetLongFlag(Fcb->Flags, FCB_DELETE_PENDING);

                FsRtlNotifyFullChangeDirectory(
                    Vcb->NotifySync,
                    &Vcb->NotifyList,
                    Ccb,
                    NULL,
                    FALSE,
                    FALSE,
                    0,
                    NULL,
                    NULL,
                    NULL );
            }

            FsRtlNotifyCleanup(Vcb->NotifySync, &Vcb->NotifyList, Ccb);
        }

        ASSERT((Ccb->Identifier.Type == EXT2CCB) &&
               (Ccb->Identifier.Size == sizeof(EXT2_CCB)));

        /* the link was followed: only the link is to be deleted, the Fcb
           is the one of it's target */
        SymLinkDelete = (BOOLEAN)(Ccb->SymLink && IsFlagOn(Ccb->Flags, CCB_DELETE_ON_CLOSE));

        Ext2DerefXcb(&Vcb->OpenHandleCount);
        Ext2DerefXcb(&Fcb->OpenHandleCount);

        if (IsFlagOn(FileObject->Flags, FO_FILE_MODIFIED)) {
            Fcb->Mcb->FileAttr |= FILE_ATTRIBUTE_ARCHIVE;
        }

        if (IsDirectory(Fcb)) {

            ext3_release_dir(Fcb->Inode, &Ccb->filp);

        } else {

            if ( IsFlagOn(FileObject->Flags, FO_FILE_MODIFIED) &&
                    !IsFlagOn(Ccb->Flags, CCB_LAST_WRITE_UPDATED)) {

                LARGE_INTEGER   SysTime;
                KeQuerySystemTime(&SysTime);

                Ext2SetInodeTime(&SysTime, &Fcb->Inode->i_mtime, &Fcb->Inode->i_mtime_extra);
                Ext2SetInodeTime(&SysTime, &Fcb->Inode->i_atime, &Fcb->Inode->i_atime_extra);
                Fcb->Mcb->LastAccessTime = Fcb->Mcb->LastWriteTime = Ext2GetInodeTime(Fcb->Inode->i_atime, Fcb->Inode->i_atime_extra);

                Ext2SaveInode(IrpContext, Vcb, Fcb->Inode);

                Ext2NotifyReportChange(
                    IrpContext,
                    Vcb,
                    Fcb->Mcb,
                    FILE_NOTIFY_CHANGE_ATTRIBUTES |
                    FILE_NOTIFY_CHANGE_LAST_WRITE |
                    FILE_NOTIFY_CHANGE_LAST_ACCESS,
                    FILE_ACTION_MODIFIED );
            }

            FsRtlCheckOplock( &Fcb->Oplock,
                              Irp,
                              IrpContext,
                              NULL,
                              NULL );

            Fcb->Header.IsFastIoPossible = Ext2IsFastIoPossible(Fcb);

            if (!IsFlagOn(FileObject->Flags, FO_CACHE_SUPPORTED)) {
                Fcb->NonCachedOpenCount--;
            }

            if (IsFlagOn(Ccb->Flags, CCB_DELETE_ON_CLOSE) && !Ccb->SymLink)  {
                SetLongFlag(Fcb->Flags, FCB_DELETE_PENDING);
            }

            //
            // Drop any byte range locks this process may have on the file.
            //

            FsRtlFastUnlockAll(
                &Fcb->FileLockAnchor,
                FileObject,
                IoGetRequestorProcess(Irp),
                NULL  );

            //
            // If there are no byte range locks owned by other processes on the
            // file the fast I/O read/write functions doesn't have to check for
            // locks so we set IsFastIoPossible to FastIoIsPossible again.
            //
            if (!FsRtlGetNextFileLock(&Fcb->FileLockAnchor, TRUE)) {
                if (Fcb->Header.IsFastIoPossible != FastIoIsPossible) {
#if EXT2_DEBUG
                    DEBUG(DL_INF, (": %-16.16s %-31s %wZ\n",
                                   Ext2GetCurrentProcessName(),
                                   "FastIoIsPossible",
                                   &Fcb->Mcb->FullName
                                  ));
#endif

                    Fcb->Header.IsFastIoPossible = FastIoIsPossible;
                }
            }

            if (Fcb->OpenHandleCount == 0 && FlagOn(Fcb->Flags, FCB_ALLOC_IN_CREATE |
                                                                FCB_ALLOC_IN_WRITE |
                                                                FCB_ALLOC_IN_SETINFO) ){

                if (FlagOn(Fcb->Flags, FCB_ALLOC_IN_SETINFO)) {

                    Ext2FlushMappedData(Fcb, Fcb->Header.FileSize.QuadPart);
                    if (Fcb->Header.ValidDataLength.QuadPart < Fcb->Header.FileSize.QuadPart) {

                        LARGE_INTEGER ZeroEnd = Fcb->Header.AllocationSize;
                        BOOLEAN       Zeroed;

                        /* the new blocks of extents are marked as unwritten, and
                           those of other files are not allocated yet, but not the
                           block with the old end of the file */
                    #if EXT2_PRE_ALLOCATION_SUPPORT
                        if (INODE_HAS_EXTENT(Fcb->Inode) ||
                            Ext2CanPromise(Vcb, Fcb->Mcb))
                    #endif
                        {
                            ZeroEnd.QuadPart = CEILING_ALIGNED(ULONGLONG,
                                (ULONGLONG)Fcb->Header.ValidDataLength.QuadPart,
                                (ULONGLONG)BLOCK_SIZE);
                        }

                        if (ZeroEnd.QuadPart > Fcb->Header.ValidDataLength.QuadPart) {
                            __try {
                                /* without a cache map CcZeroData can only write
                                   whole sectors */
                                if (FileObject->PrivateCacheMap == NULL) {
                                    CcInitializeCacheMap(
                                        FileObject,
                                        (PCC_FILE_SIZES)(&Fcb->Header.AllocationSize),
                                        FALSE,
                                        &Ext2Global->CacheManagerCallbacks,
                                        Fcb );
                                }
                                Ext2ZeroCache( FileObject,
                                               &Fcb->Header.ValidDataLength,
                                               &ZeroEnd,
                                               TRUE,
                                               &Zeroed);
                            } __except (EXCEPTION_EXECUTE_HANDLER) {
                                DbgBreak();
                            }
                        }
                    }
                }

                /* the blocks after the end of the file were allocated in advance,
                   they are freed as NTFS does. Nothing marks them in an ext2 or
                   ext3 volume, and e2fsck would make the file longer. */
                if (FlagOn(Fcb->Flags, FCB_ALLOC_IN_CREATE) ||
                    Fcb->Header.AllocationSize.QuadPart >=
                    (LONGLONG)Fcb->Mcb->Inode.i_size + (LONGLONG)BLOCK_SIZE) {

                    LARGE_INTEGER Size;

                    ExAcquireResourceExclusiveLite(&Fcb->PagingIoResource, TRUE);
                    FcbPagingIoResourceAcquired = TRUE;

                    Size.QuadPart = CEILING_ALIGNED(ULONGLONG,
                                                    (ULONGLONG)Fcb->Mcb->Inode.i_size,
                                                    (ULONGLONG)BLOCK_SIZE);
                    if (!IsFlagOn(Fcb->Flags, FCB_DELETE_PENDING)) {

                        Ext2TruncateFile(IrpContext, Vcb, Fcb->Mcb, &Size);
                        Fcb->Header.AllocationSize = Size;
                        Fcb->Header.FileSize.QuadPart = Fcb->Mcb->Inode.i_size;
                        if (Fcb->Header.ValidDataLength.QuadPart > Fcb->Header.FileSize.QuadPart)
                            Fcb->Header.ValidDataLength.QuadPart = Fcb->Header.FileSize.QuadPart;
                        if (CcIsFileCached(FileObject)) {
                            CcSetFileSizes(FileObject,
                                           (PCC_FILE_SIZES)(&(Fcb->Header.AllocationSize)));
                        }
                    }
                    ClearLongFlag(Fcb->Flags, FCB_ALLOC_IN_CREATE|FCB_ALLOC_IN_WRITE|FCB_ALLOC_IN_SETINFO|FCB_ALLOC_AHEAD);
                    ExReleaseResourceLite(&Fcb->PagingIoResource);
                    FcbPagingIoResourceAcquired = FALSE;
                }
            }
        }

        IoRemoveShareAccess(FileObject, &Fcb->ShareAccess);

        if (!IsDirectory(Fcb)) {

            IO_STATUS_BLOCK FlushIoStatus = {0};

            if ( IsFlagOn(FileObject->Flags, FO_CACHE_SUPPORTED) &&
                    (Fcb->NonCachedOpenCount == Fcb->OpenHandleCount) &&
                    (Fcb->SectionObject.DataSectionObject != NULL)) {

                /* The lazy writer writes the data later, as it does for the
                   file systems of Windows, unless the device can be unplugged
                   or the cache is about to be purged. */
                if (!IsVcbReadOnly(Vcb) &&
                    (IsFlagOn(Vcb->Flags, VCB_DEFERRED_FLUSH) ||
                     IsFlagOn(Fcb->Flags, FCB_DELETE_PENDING) ||
                     Fcb->NonCachedOpenCount > 0)) {
                    Ext2FlushCache(Fcb, NULL, 0, &FlushIoStatus);
                    ClearLongFlag(Fcb->Flags, FCB_FILE_MODIFIED);
                }

                /* purge cache if all remaining openings are non-cached, but not
                   what could not be written: it can still be written later */
                if ((Fcb->NonCachedOpenCount > 0 &&
                     NT_SUCCESS(FlushIoStatus.Status) &&
                     !Ext2IsStale(Fcb, 0, MAXLONGLONG)) ||
                    IsFlagOn(Fcb->Flags, FCB_DELETE_PENDING)) {
                    if (ExAcquireResourceExclusiveLite(&(Fcb->PagingIoResource), TRUE)) {
                        ExReleaseResourceLite(&(Fcb->PagingIoResource));
                    }

                    /* CcPurge could generate recursive IRP_MJ_CLOSE request */
                    CcPurgeCacheSection( &Fcb->SectionObject,
                                         NULL,
                                         0,
                                         FALSE );
                }

            } else if (IsFlagOn(Vcb->Flags, VCB_DEFERRED_FLUSH) &&
                       IsFlagOn(FileObject->Flags, FO_FILE_MODIFIED) &&
                       (Fcb->SectionObject.DataSectionObject != NULL) &&
                       !IsFlagOn(Fcb->Flags, FCB_DELETE_PENDING) &&
                       !IsVcbReadOnly(Vcb)) {

                /* the file is still opened by others, but the device could be
                   removed before the last handle is closed */
                Ext2FlushCache(Fcb, NULL, 0, &FlushIoStatus);
            }

            /* closing a file can't return an error to the program */
            if (!NT_SUCCESS(FlushIoStatus.Status) &&
                !IsFlagOn(Fcb->Flags, FCB_DELETE_PENDING)) {
                Ext2ReportLostWrite(Vcb, Fcb, FlushIoStatus.Status);
            }

            CcUninitializeCacheMap(FileObject, NULL, NULL);
        }

        FileDelete = IsFlagOn(Fcb->Flags, FCB_DELETE_PENDING) &&
                     Fcb->OpenHandleCount == 0;

        if (SymLinkDelete || FileDelete) {

            //
            // Ext2DeleteFile will acquire these lock inside
            //

            if (FcbResourceAcquired) {
                ExReleaseResourceLite(&Fcb->MainResource);
                FcbResourceAcquired = FALSE;
            }

            //
            //  this link and/or this file is to be deleted ...
            //
            if (SymLinkDelete) {
                FileObject->DeletePending = FALSE;
                Ext2DeleteAndNotify(IrpContext, Vcb, NULL, Ccb->SymLink);
            }

            if (FileDelete) {
                Ext2DeleteAndNotify(IrpContext, Vcb, Fcb, Mcb);
            }

            //
            // re-acquire the main resource lock
            //

            FcbResourceAcquired =
                ExAcquireResourceExclusiveLite(
                    &Fcb->MainResource,
                    TRUE
                );
            if (FileDelete) {
                 SetFlag(FileObject->Flags, FO_FILE_MODIFIED);
                if (CcIsFileCached(FileObject)) {
                    CcSetFileSizes(FileObject,
                                   (PCC_FILE_SIZES)(&(Fcb->Header.AllocationSize)));
                }
            }
        }

        DEBUG(DL_INF, ( "Ext2Cleanup: OpenCount=%u ReferCount=%u NonCahcedCount=%xh %wZ\n",
                        Fcb->OpenHandleCount, Fcb->ReferenceCount, Fcb->NonCachedOpenCount, &Fcb->Mcb->FullName));

        Status = STATUS_SUCCESS;

        if (FileObject) {
            SetFlag(FileObject->Flags, FO_CLEANUP_COMPLETE);
        }

        /* The group desc blocks are always pinned, so the lazy writer never
           writes them. Flush all the metadata now if the device could be
           removed without notice. Vcb lock must not be acquired after Fcb's.
           Not for a handle which modified nothing: a filter driver opens the
           directory of each new file, the changes would be written twice. */
        if (IsFlagOn(Vcb->Flags, VCB_DEFERRED_FLUSH) &&
            (SymLinkDelete || FileDelete ||
             IsFlagOn(Ccb->Flags, CCB_METADATA_MODIFIED) ||
             IsFlagOn(FileObject->Flags, FO_FILE_MODIFIED)) &&
            !IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED) &&
            Vcb->MetadataDirty && !IsVcbReadOnly(Vcb)) {

            NTSTATUS FlushStatus;

            if (FcbResourceAcquired) {
                ExReleaseResourceLite(&Fcb->MainResource);
                FcbResourceAcquired = FALSE;
            }

            if (JournalAcquired) {
                Ext2JournalEnd(Vcb);
                JournalAcquired = FALSE;
            }

            if (IsVcbJournaling(Vcb)) {
                FlushStatus = Ext2JournalSyncLog(Vcb);
            } else {
                ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
                VcbResourceAcquired = TRUE;
                FlushStatus = Ext2FlushVolume(IrpContext, Vcb, FALSE);
            }
            if (!NT_SUCCESS(FlushStatus)) {
                DEBUG(DL_ERR, ( "Ext2Cleanup: failed to flush metadata: %xh\n",
                                FlushStatus));
                Ext2ReportLostWrite(Vcb, NULL, FlushStatus);
            }
        }

    } __finally {

        if (FcbPagingIoResourceAcquired) {
            ExReleaseResourceLite(&Fcb->PagingIoResource);
        }

        if (FcbResourceAcquired) {
            ExReleaseResourceLite(&Fcb->MainResource);
        }

        if (VcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }

        if (JournalAcquired) {
            Ext2JournalEnd(Vcb);
        }

        if (!IrpContext->ExceptionInProgress) {
            if (Status == STATUS_PENDING) {
                Ext2QueueRequest(IrpContext);
            } else {
                IrpContext->Irp->IoStatus.Status = Status;
                Ext2CompleteIrpContext(IrpContext, Status);
            }
        }
    }

    return Status;
}
