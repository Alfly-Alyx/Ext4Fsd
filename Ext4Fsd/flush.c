/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             flush.c
 * PROGRAMMER:       Matt Wu <mattwu@163.com>
 * HOMEPAGE:         http://www.ext2fsd.com
 * UPDATE HISTORY:
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"
#include <ntiologc.h>

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

/*
 * Tell the user and the system log that cached data could not be written, as
 * the cache manager and NTFS do ("Delayed Write Failed"). It is needed when the
 * driver flushes the cache itself and there is no caller to return the error
 * to. A file is reported once, until it is written again. Without Fcb, metadata
 * was lost: this is reported once for each mount.
 */
VOID
Ext2ReportLostWrite (
    IN PEXT2_VCB            Vcb,
    IN PEXT2_FCB            Fcb,
    IN NTSTATUS             Status
)
{
    ULONGLONG                   Buffer[32];
    POBJECT_NAME_INFORMATION    Device = (POBJECT_NAME_INFORMATION)Buffer;
    PIO_ERROR_LOG_PACKET        Entry;
    UNICODE_STRING              Name;
    ULONG                       Length;

    /* the data is still in the cache and will be written later */
    if (Status == STATUS_FILE_LOCK_CONFLICT || IsMemoryMissing(Status)) {
        return;
    }

    if (Fcb == NULL) {
        if (IsFlagOn(Vcb->Flags, VCB_METADATA_LOST)) {
            return;
        }
        SetLongFlag(Vcb->Flags, VCB_METADATA_LOST);
    } else {
        if (IsFlagOn(Fcb->Flags, FCB_LOST_WRITE)) {
            return;
        }
        SetLongFlag(Fcb->Flags, FCB_LOST_WRITE);
    }

    DEBUG(DL_ERR, ( "Ext2ReportLostWrite: %xh %wZ\n", Status,
                    Fcb ? &Fcb->Mcb->FullName : NULL));

    if (!NT_SUCCESS(ObQueryNameString(Vcb->Vpb->RealDevice, Device,
                                      sizeof(Buffer), &Length))) {
        return;
    }

    /* \Device\HarddiskVolume5\folder\file */
    Length = Device->Name.Length + (Fcb ? Fcb->Mcb->FullName.Length : 0);
    if (Length > MAXUSHORT - sizeof(WCHAR)) {
        return;
    }

    Name.Length = 0;
    Name.MaximumLength = (USHORT)(Length + sizeof(WCHAR));
    Name.Buffer = Ext2AllocatePool(PagedPool, Name.MaximumLength, EXT2_FNAME_MAGIC);
    if (Name.Buffer == NULL) {
        return;
    }

    RtlZeroMemory(Name.Buffer, Name.MaximumLength);
    RtlAppendUnicodeStringToString(&Name, &Device->Name);
    if (Fcb) {
        RtlAppendUnicodeStringToString(&Name, &Fcb->Mcb->FullName);
    }

    IoRaiseInformationalHardError(STATUS_LOST_WRITEBEHIND_DATA, &Name, NULL);

    /* the size of an entry is limited: cut long names */
    Length = min((ULONG)Name.Length, ERROR_LOG_MAXIMUM_SIZE -
                 sizeof(IO_ERROR_LOG_PACKET) - sizeof(WCHAR)) &
             ~((ULONG)sizeof(WCHAR) - 1);
    Entry = IoAllocateErrorLogEntry(Vcb->DeviceObject->DriverObject,
                (UCHAR)(sizeof(IO_ERROR_LOG_PACKET) + Length + sizeof(WCHAR)));
    if (Entry) {
        RtlZeroMemory(Entry, sizeof(IO_ERROR_LOG_PACKET) + Length + sizeof(WCHAR));
        Entry->ErrorCode = IO_LOST_DELAYED_WRITE;
        Entry->FinalStatus = Status;
        Entry->NumberOfStrings = 1;
        Entry->StringOffset = sizeof(IO_ERROR_LOG_PACKET);
        RtlCopyMemory((PUCHAR)Entry + sizeof(IO_ERROR_LOG_PACKET),
                      Name.Buffer, Length);
        IoWriteErrorLogEntry(Entry);
    }

    Ext2FreePool(Name.Buffer, EXT2_FNAME_MAGIC);
}

/* [Start, End) was written, or the disk has refused it */
static VOID
Ext2RefusedUpdate (
    IN PEXT2_REFUSED        Refused,
    IN LONGLONG             Start,
    IN LONGLONG             End,
    IN BOOLEAN              Written
)
{
    ULONG   i = 0, Near = 0;

    while (i < Refused->Count) {

        LONGLONG    s = Refused->Range[i].Start;
        LONGLONG    e = Refused->Range[i].End;

        if (!Written && Start <= e && End >= s) {

            /* merge them */
            Start = min(Start, s);
            End = max(End, e);

        } else if (Written && Start <= s && End >= e) {

            /* nothing of it is left */

        } else {

            if (Written && Start < e && End > s) {
                if (Start <= s) {
                    Refused->Range[i].Start = End;
                } else if (End >= e) {
                    Refused->Range[i].End = Start;
                } else if (Refused->Count < EXT2_REFUSED_MAX) {
                    Refused->Range[i].End = Start;
                    Refused->Range[Refused->Count].Start = End;
                    Refused->Range[Refused->Count].End = e;
                    Refused->Count++;
                }
            }
            i++;
            continue;
        }

        Refused->Count--;
        Refused->Range[i] = Refused->Range[Refused->Count];
    }

    if (Written) {
        return;
    }

    if (Refused->Count < EXT2_REFUSED_MAX) {
        Refused->Range[Refused->Count].Start = Start;
        Refused->Range[Refused->Count].End = End;
        Refused->Count++;
        return;
    }

    /* no place: extend the nearest one */
#define REFUSED_GAP(i) (Start > Refused->Range[i].End ?     \
                        Start - Refused->Range[i].End :     \
                        Refused->Range[i].Start - End)
    for (i = 1; i < Refused->Count; i++) {
        if (REFUSED_GAP(i) < REFUSED_GAP(Near)) {
            Near = i;
        }
    }
#undef REFUSED_GAP
    Refused->Range[Near].Start = min(Start, Refused->Range[Near].Start);
    Refused->Range[Near].End = max(End, Refused->Range[Near].End);
}

/*
 * A write to the disk ends with Status. After the disk has refused a page, the
 * cache manager can forget that it must be written, and the next flush succeeds:
 * so remember it. Called for every irp before it is completed, maybe by a
 * completion routine.
 */
VOID
Ext2NoteWrite (
    IN PIRP                 Irp,
    IN NTSTATUS             Status
)
{
    PIO_STACK_LOCATION      IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PEXT2_FCBVCB            Xcb;
    LONGLONG                Start;
    KIRQL                   Irql;

    if (IrpSp->MajorFunction != IRP_MJ_WRITE || IrpSp->FileObject == NULL ||
        !IsFlagOn(Irp->Flags, IRP_PAGING_IO | IRP_NOCACHE)) {
        return;
    }

    Xcb = (PEXT2_FCBVCB) IrpSp->FileObject->FsContext;
    Start = IrpSp->Parameters.Write.ByteOffset.QuadPart;

    if (Xcb == NULL || Start < 0 || IrpSp->Parameters.Write.Length == 0) {
        return;
    }

    if (NT_SUCCESS(Status)) {

        if (Xcb->Refused.Count == 0) {
            return;
        }

    } else if (!IsFlagOn(Irp->Flags, IRP_PAGING_IO) || IsMemoryMissing(Status) ||
               Status == STATUS_FILE_LOCK_CONFLICT || Status == STATUS_TOO_LATE) {

        /* the program is told, the page stays modified, or the volume is gone */
        return;
    }

    KeAcquireSpinLock(&Xcb->Refused.Lock, &Irql);
    Ext2RefusedUpdate(&Xcb->Refused, Start,
                      Start + IrpSp->Parameters.Write.Length,
                      NT_SUCCESS(Status));
    if (!NT_SUCCESS(Status)) {
        Xcb->Refused.Forgotten = FALSE;
        Xcb->Refused.Status = Status;
        Xcb->Refused.Time = KeQueryInterruptTime();
    }
    KeReleaseSpinLock(&Xcb->Refused.Lock, Irql);
}

/* the file was truncated: what was after its end is not missing any more */
VOID
Ext2TrimRefused (
    IN PEXT2_FCB            Fcb
)
{
    KIRQL                   Irql;

    if (Fcb->Refused.Count == 0) {
        return;
    }

    KeAcquireSpinLock(&Fcb->Refused.Lock, &Irql);
    Ext2RefusedUpdate(&Fcb->Refused, CEILING_ALIGNED(LONGLONG,
                          Fcb->Header.FileSize.QuadPart, (LONGLONG)PAGE_SIZE),
                      MAXLONGLONG, TRUE);
    KeReleaseSpinLock(&Fcb->Refused.Lock, Irql);
}

/*
 * The cache of Fcb, or of the volume without Fcb, was flushed with Status. Returns
 * an error if something in this range was refused and not written since. If nobody
 * has tried again for some time, it was forgotten: the data is lost. This is
 * reported, and it's not an obstacle any more for the next lock or dismount. The
 * caller isn't always a program that wants to know: see Ext2TellLoss.
 */
NTSTATUS
Ext2CheckRefused (
    IN PEXT2_VCB            Vcb,
    IN PEXT2_FCB            Fcb,
    IN LONGLONG             Offset,
    IN LONGLONG             Length,
    IN NTSTATUS             Status
)
{
    PEXT2_REFUSED           Refused = Fcb ? &Fcb->Refused : &Vcb->Refused;
    BOOLEAN                 Lost = FALSE;
    KIRQL                   Irql;
    ULONG                   i;

    if (!NT_SUCCESS(Status) || Refused->Count == 0 || Refused->Forgotten) {
        return Status;
    }

    if (Fcb) {
        Ext2TrimRefused(Fcb);
    }

    KeAcquireSpinLock(&Refused->Lock, &Irql);
    for (i = 0; i < Refused->Count; i++) {
        if (Offset < Refused->Range[i].End &&
            Refused->Range[i].Start < Offset + Length) {
            Status = Refused->Status;
            break;
        }
    }

    if (!NT_SUCCESS(Status) &&
        ((Fcb && Fcb->SectionObject.DataSectionObject == NULL) ||
         KeQueryInterruptTime() - Refused->Time > EXT2_REFUSED_TIME)) {
        Refused->Forgotten = TRUE;
        Refused->Losses.Status = Vcb->Losses.Status = Status;
        InterlockedIncrement(&Refused->Losses.Count);
        InterlockedIncrement(&Vcb->Losses.Count);
        Lost = TRUE;
    }

    KeReleaseSpinLock(&Refused->Lock, Irql);

    if (Lost) {
        Ext2ReportLostWrite(Vcb, Fcb, Status);
    }

    return Status;
}

/* Is the content of the disk older than what was written to this range? */
BOOLEAN
Ext2IsStale (
    IN PEXT2_FCB            Fcb,
    IN LONGLONG             Offset,
    IN LONGLONG             Length
)
{
    PEXT2_REFUSED           Refused = &Fcb->Refused;
    BOOLEAN                 Found = FALSE;
    KIRQL                   Irql;
    ULONG                   i;

    if (Refused->Count == 0) {
        return FALSE;
    }
    Ext2TrimRefused(Fcb);

    KeAcquireSpinLock(&Refused->Lock, &Irql);
    for (i = 0; i < Refused->Count; i++) {
        if (Offset < Refused->Range[i].End &&
            Refused->Range[i].Start < Offset + Length) {
            Found = TRUE;
        }
    }
    KeReleaseSpinLock(&Refused->Lock, Irql);

    return Found;
}

static NTSTATUS
Ext2TellLosses (
    IN PEXT2_LOSSES         Losses,
    IN OUT PLONG            Seen,
    IN NTSTATUS             Status
)
{
    LONG                    Count = Losses->Count;

    /* another error doesn't tell that data was lost */
    if (*Seen == Count || (!NT_SUCCESS(Status) && Status != Losses->Status)) {
        return Status;
    }

    *Seen = Losses->Told = Count;
    return Losses->Status;
}

/*
 * A program asks for a flush with FileObject, which ended with Status. If data was
 * lost since this handle was opened, or before without any program being told, the
 * flush fails once, even if the lazy writer or somebody else has found it first.
 */
NTSTATUS
Ext2TellLoss (
    IN PEXT2_VCB            Vcb,
    IN PFILE_OBJECT         FileObject,
    IN NTSTATUS             Status
)
{
    PEXT2_FCBVCB            Xcb = (PEXT2_FCBVCB) FileObject->FsContext;
    PEXT2_CCB               Ccb = (PEXT2_CCB) FileObject->FsContext2;

    if (Xcb == NULL || Ccb == NULL) {
        return Status;
    }

    if (Xcb->Identifier.Type == EXT2VCB) {
        return Ext2TellLosses(&Vcb->Losses, &Ccb->VolumeLossSeen, Status);
    }

    Status = Ext2TellLosses(&Xcb->Refused.Losses, &Ccb->LossSeen, Status);
    return Ext2TellLosses(&Vcb->Refused.Losses, &Ccb->VolumeLossSeen, Status);
}

/* CcFlushCache, but it does not succeed if the disk has refused something */
VOID
Ext2FlushCache (
    IN PEXT2_FCB            Fcb,
    IN PLARGE_INTEGER       Offset,
    IN ULONG                Length,
    OUT PIO_STATUS_BLOCK    IoStatus
)
{
    CcFlushCache(&Fcb->SectionObject, Offset, Length, IoStatus);
    IoStatus->Status = Ext2CheckRefused(Fcb->Vcb, Fcb,
                                        Offset ? Offset->QuadPart : 0,
                                        Offset ? Length : MAXLONGLONG,
                                        IoStatus->Status);
}

NTSTATUS
Ext2FlushVolume (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN BOOLEAN              bShutDown
)
{
    DEBUG(DL_INF, ( "Ext2FlushVolume: Flushing Vcb ...\n"));

    if (IsVcbJournaling(Vcb)) {
        NTSTATUS Status = Ext2JournalTryCommit(Vcb);
        Ext2FlushVcb(Vcb);
        return Status;
    }

    ExAcquireSharedStarveExclusive(&Vcb->PagingIoResource, TRUE);
    ExReleaseResourceLite(&Vcb->PagingIoResource);

    return Ext2FlushVcb(Vcb);
}

NTSTATUS
Ext2FlushFile (
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_FCB            Fcb,
    IN PEXT2_CCB            Ccb
)
{
    IO_STATUS_BLOCK     IoStatus = {0};

    ASSERT(Fcb != NULL);
    ASSERT((Fcb->Identifier.Type == EXT2FCB) &&
           (Fcb->Identifier.Size == sizeof(EXT2_FCB)));

    __try {

        /* do nothing if target fie was deleted */
        if (FlagOn(Fcb->Flags, FCB_DELETE_PENDING)) {
            IoStatus.Status = STATUS_FILE_DELETED;
            __leave;
        }

        /* update timestamp and achieve attribute */
        if (Ccb != NULL) {

            if (!IsFlagOn(Ccb->Flags, CCB_LAST_WRITE_UPDATED)) {

                LARGE_INTEGER   SysTime;
                KeQuerySystemTime(&SysTime);

                Ext2SetInodeTime(&SysTime, &Fcb->Inode->i_mtime, &Fcb->Inode->i_mtime_extra);
                Fcb->Mcb->LastWriteTime = Ext2GetInodeTime(Fcb->Inode->i_mtime, Fcb->Inode->i_mtime_extra);

                if (IsVcbJournaling(Fcb->Vcb)) {
                    Ext2JournalBegin(Fcb->Vcb, 0, TRUE);
                    Ext2SaveInode(IrpContext, Fcb->Vcb, Fcb->Inode);
                    Ext2JournalEnd(Fcb->Vcb);
                } else {
                    Ext2SaveInode(IrpContext, Fcb->Vcb, Fcb->Inode);
                }
            }
        }

        if (IsDirectory(Fcb)) {
            IoStatus.Status = STATUS_SUCCESS;
            __leave;
        }

        DEBUG(DL_INF, ( "Ext2FlushFile: Flushing File Inode=%xh %S ...\n",
                        Fcb->Inode->i_ino, Fcb->Mcb->ShortName.Buffer));

        Ext2FlushCache(Fcb, NULL, 0, &IoStatus);
        ClearFlag(Fcb->Flags, FCB_FILE_MODIFIED);

        /* see Ext2PagingWriteStatus: no program has locked the file */
        if (IoStatus.Status == STATUS_FILE_LOCK_CONFLICT) {
            IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
        }

    } __finally {

        /* do cleanup here */
    }

    return IoStatus.Status;
}

/*
 * All Fcbs of the volume, each with a reference. The list can only be read with
 * FcbLock: Ext2QueryUnusedFcb moves Fcbs to a list of its own thread and frees
 * them, and it changes the order of the others. FcbLock can't be kept while a
 * file is flushed. Drop the references with Ext2DerefXcb, then free the array.
 */
static PEXT2_FCB *
Ext2ReferenceFcbs(
    IN PEXT2_VCB            Vcb,
    OUT PULONG              Count
)
{
    PEXT2_FCB      *Fcbs;
    PLIST_ENTRY     ListEntry;
    ULONG           Total = 0;

    *Count = 0;

    ExAcquireResourceSharedLite(&Vcb->FcbLock, TRUE);

    for (ListEntry = Vcb->FcbList.Flink;
            ListEntry != &Vcb->FcbList;
            ListEntry = ListEntry->Flink ) {
        Total++;
    }

    Fcbs = Ext2AllocatePool(PagedPool, (Total + 1) * sizeof(PEXT2_FCB),
                            EXT2_FLIST_MAGIC);
    if (Fcbs) {
        for (ListEntry = Vcb->FcbList.Flink;
                ListEntry != &Vcb->FcbList;
                ListEntry = ListEntry->Flink ) {
            Fcbs[*Count] = CONTAINING_RECORD(ListEntry, EXT2_FCB, Next);
            Ext2ReferXcb(&Fcbs[*Count]->ReferenceCount);
            (*Count)++;
        }
    }

    ExReleaseResourceLite(&Vcb->FcbLock);

    return Fcbs;
}

NTSTATUS
Ext2FlushFiles(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN BOOLEAN              bShutDown
)
{
    NTSTATUS        Status = STATUS_SUCCESS, rc;

    PEXT2_FCB       Fcb, *Fcbs;
    ULONG           Count, i;

    if (IsVcbReadOnly(Vcb)) {
        return STATUS_SUCCESS;
    }

    DEBUG(DL_INF, ( "Flushing Files ...\n"));

    Fcbs = Ext2ReferenceFcbs(Vcb, &Count);
    if (Fcbs == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    // Flush all Fcbs in Vcb list queue.
    for (i = 0; i < Count; i++) {

        Fcb = Fcbs[i];
        ExAcquireResourceExclusiveLite(
            &Fcb->MainResource, TRUE);
        rc = Ext2FlushFile(IrpContext, Fcb, NULL);

        /* go on with the other files, but report the first error. The program
           which wrote the file can't be told: it may have closed it. */
        if (!NT_SUCCESS(rc) && rc != STATUS_FILE_DELETED) {
            Ext2ReportLostWrite(Vcb, Fcb, rc);
            if (NT_SUCCESS(Status))
                Status = rc;
        }
        ExReleaseResourceLite(&Fcb->MainResource);
        Ext2DerefXcb(&Fcb->ReferenceCount);
    }
    Ext2FreePool(Fcbs, EXT2_FLIST_MAGIC);

    return Status;
}

/*
 * Write everything before the volume is given to somebody else. If it fails, the
 * data is still in the cache: the caller must refuse what was asked, so that it
 * can be written later. Once nothing more can be written, there is nothing to wait
 * for.
 */
NTSTATUS
Ext2FlushAll(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb
)
{
    NTSTATUS        Status, VolumeStatus;

    Status = Ext2FlushFiles(IrpContext, Vcb, FALSE);
    VolumeStatus = Ext2FlushVolume(IrpContext, Vcb, FALSE);

    if (!IsVcbWritable(Vcb)) {
        return STATUS_SUCCESS;
    }

    /* the caller uses Ext2JournalSync for the metadata */
    if (IsVcbJournaling(Vcb)) {
        return Status;
    }

    return NT_SUCCESS(Status) ? VolumeStatus : Status;
}

NTSTATUS
Ext2Flush (IN PEXT2_IRP_CONTEXT IrpContext)
{
    NTSTATUS                Status = STATUS_SUCCESS;

    PIRP                    Irp = NULL;
    PIO_STACK_LOCATION      IrpSp = NULL;

    PEXT2_VCB               Vcb = NULL;
    PEXT2_FCB               Fcb = NULL;
    PEXT2_FCBVCB            FcbOrVcb = NULL;
    PEXT2_CCB               Ccb = NULL;
    PFILE_OBJECT            FileObject = NULL;

    PDEVICE_OBJECT          DeviceObject = NULL;

    NTSTATUS                VolumeStatus;

    BOOLEAN                 MainResourceAcquired = FALSE;
    BOOLEAN                 VcbResourceAcquired = FALSE;

    __try {

        ASSERT(IrpContext);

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
        if (IsVcbReadOnly(Vcb)) {
            Status = Ext2TellLoss(Vcb, FileObject, STATUS_SUCCESS);
            /* what was modified before a failed commit is not on the disk. The
               owner of the volume lock writes to the disk itself. */
            if (Vcb->Journal.State == EXT2_JOURNAL_ABORTED &&
                !(IsFlagOn(Vcb->Flags, VCB_VOLUME_LOCKED) &&
                  Vcb->LockFile == FileObject)) {
                Status = STATUS_MEDIA_WRITE_PROTECTED;
            }
            __leave;
        }

        Irp = IrpContext->Irp;
        IrpSp = IoGetCurrentIrpStackLocation(Irp);

        FcbOrVcb = (PEXT2_FCBVCB) FileObject->FsContext;
        ASSERT(FcbOrVcb != NULL);

        /* the cache was purged, so there is nothing left to be written */
        if (FcbOrVcb->Identifier.Type == EXT2FCB &&
            IsFlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING)) {
            Status = STATUS_VOLUME_DISMOUNTED;
            __leave;
        }

        Ccb = (PEXT2_CCB) FileObject->FsContext2;
        if (Ccb == NULL) {
            Status =  STATUS_SUCCESS;
            __leave;
        }

        MainResourceAcquired =
            ExAcquireResourceExclusiveLite(&FcbOrVcb->MainResource, TRUE);
        ASSERT(MainResourceAcquired);
        DEBUG(DL_INF, ("Ext2Flush-pre:  total mcb records=%u\n",
                       FsRtlNumberOfRunsInLargeMcb(&Vcb->Extents)));

        if (FcbOrVcb->Identifier.Type == EXT2VCB) {

            Ext2VerifyVcb(IrpContext, Vcb);
            Status = Ext2FlushFiles(IrpContext, (PEXT2_VCB)(FcbOrVcb), FALSE);

            /* flush the metadata too, even if a file could not be flushed */
            VolumeStatus = Ext2FlushVolume(IrpContext, (PEXT2_VCB)(FcbOrVcb), FALSE);
            if (NT_SUCCESS(Status)) {
                Status = VolumeStatus;
            }

            if (IsVcbJournaling(Vcb)) {
                ExReleaseResourceLite(&FcbOrVcb->MainResource);
                MainResourceAcquired = FALSE;
                VolumeStatus = Ext2JournalSync(Vcb, FALSE);
                if (NT_SUCCESS(Status)) {
                    Status = VolumeStatus;
                }
            }

            if (NT_SUCCESS(Status) && IsFlagOn(Vcb->Volume->Flags, FO_FILE_MODIFIED)) {
                ClearFlag(Vcb->Volume->Flags, FO_FILE_MODIFIED);
            }

        } else if (FcbOrVcb->Identifier.Type == EXT2FCB) {

            Fcb = (PEXT2_FCB)(FcbOrVcb);

            Status = Ext2FlushFile(IrpContext, Fcb, Ccb);
            if (NT_SUCCESS(Status)) {
                if (IsFlagOn(FileObject->Flags, FO_FILE_MODIFIED)) {
                    Fcb->Mcb->FileAttr |= FILE_ATTRIBUTE_ARCHIVE;
                    ClearFlag(FileObject->Flags, FO_FILE_MODIFIED);
                }

                /* The data can't be found on the disk without the inode, block
                   map, bitmaps and group desc. The Vcb lock must be acquired
                   before any Fcb lock, so release the latter first. */
                ExReleaseResourceLite(&Fcb->MainResource);
                MainResourceAcquired = FALSE;

                if (IsVcbJournaling(Vcb)) {
                    Status = Ext2JournalSync(Vcb, FALSE);
                } else {
                    ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
                    VcbResourceAcquired = TRUE;
                    Status = Ext2FlushVolume(IrpContext, Vcb, FALSE);
                }

            } else if (Status == STATUS_FILE_DELETED) {
                /* there is nothing to be flushed */
                Status = STATUS_SUCCESS;
            }
        }

        /* The cache can have been dropped while this waited for a lock: nothing
           was left to be written, but that isn't a success. After a dismount the
           volume itself can still be flushed, and its lock owner writes to the
           disk directly. */
        if (NT_SUCCESS(Status)) {
            if (FcbOrVcb->Identifier.Type == EXT2FCB) {
                if (FlagOn(Vcb->Flags, VCB_WRITES_STOPPED | VCB_DISMOUNT_PENDING |
                                       VCB_DEVICE_REMOVED)) {
                    Status = STATUS_VOLUME_DISMOUNTED;
                }
            } else if (IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED) &&
                       !(IsFlagOn(Vcb->Flags, VCB_VOLUME_LOCKED) &&
                         Vcb->LockFile == FileObject)) {
                Status = STATUS_VOLUME_DISMOUNTED;
            }
        }

        Status = Ext2TellLoss(Vcb, FileObject, Status);

        DEBUG(DL_INF, ("Ext2Flush-post: total mcb records=%u\n",
                       FsRtlNumberOfRunsInLargeMcb(&Vcb->Extents)));

    } __finally {

        if (MainResourceAcquired) {
            ExReleaseResourceLite(&FcbOrVcb->MainResource);
        }

        if (VcbResourceAcquired) {
            ExReleaseResourceLite(&Vcb->MainResource);
        }

        if (!IrpContext->ExceptionInProgress) {

            /* don't let the disk driver complete the irp with success if
               the cached data could not be written */
            if (NT_SUCCESS(Status) &&
                Vcb && Irp && IrpSp && Vcb->Journal.ChangeLost &&
                !(IsFlagOn(Vcb->Flags, VCB_VOLUME_LOCKED) &&
                  Vcb->LockFile == FileObject)) {

                Status = STATUS_INSUFFICIENT_RESOURCES;

            } else if (NT_SUCCESS(Status) &&
                Vcb && Irp && IrpSp && !IsVcbReadOnly(Vcb)) {

                /* Flush the physical media. The irp isn't sent to the disk
                   driver, because the journal must know if this fails. */
                Status = Ext2FlushDisk(Vcb);
            }

            Ext2CompleteIrpContext(IrpContext, Status);
        }
    }

    return Status;
}