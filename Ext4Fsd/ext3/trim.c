/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             trim.c
 * PURPOSE:          Tell the device which blocks are no longer used (TRIM)
 * HOMEPAGE:         http://www.ext2fsd.com
 * UPDATE HISTORY:
 */

/*
 * The content of a block is lost when it's trimmed, so this must only happen
 *
 *    - after the metadata that says that the block is free is on the disk.
 *      Otherwise a file could come back after a crash without its content.
 *    - before the block is allocated again.
 *
 * Ext2FreeBlock records the blocks in Journal.Freed, on volumes that have a
 * journal and on those that don't. Then
 *
 *    - with a journal, a commit moves them to Trim.Pending once it has written
 *      everything to its final place. They can't be allocated until then.
 *    - without a journal, Ext2FlusherThread does it after it has written all
 *      the metadata.
 *
 * In both cases Journal.Lock is held exclusive, so no operation that frees or
 * allocates blocks is in progress.
 *
 * Ext2TrimWorker sends the blocks of Trim.Pending to the device. No lock is held
 * during a request: the device could need one to end it. BitLocker makes the
 * request wait until it has modified its own files, which are on the volume.
 * Instead
 *
 *    - Ext2NewBlock removes the blocks that it allocates from Trim.Pending.
 *    - The blocks of a request are in Trim.Requests until its end, and can't be
 *      allocated (Ext2TrimHideRequests). At least half of the free blocks stay
 *      available.
 *    - Before somebody else can write to the device (volume locked, dismounted
 *      or mounted again), Ext2TrimSuspend waits for the end of the requests.
 *
 * Trimming is only a hint: when anything fails, the blocks are just forgotten.
 *
 * FSCTL_EXT2_TRIM_FREE_SPACE does the same as fstrim on Linux: it trims all the
 * blocks that are free, whenever they were freed. It relies on the bitmaps, and
 * so refuses to do anything when they could be wrong.
 */

/* INCLUDES *****************************************************************/

#include <ext2fs.h>

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

#define EXT2_TRIM_MAGIC         'RT2E'

/* ranges that are given to the device at once */
#define EXT2_TRIM_RANGES        252

/* groups that FSCTL_EXT2_TRIM_FREE_SPACE handles before it returns */
#define EXT2_TRIM_MAX_GROUPS    16

/* Some devices only free whole units, and only if one range covers them: 32 MB
   for the default VHDX file of a virtual machine. The free space is split on
   their boundaries. Must be a power of 2. */
#define EXT2_TRIM_UNIT          (32 * 1024 * 1024)

/* ranges in Trim.Pending. They are forgotten if there are more. */
#define EXT2_TRIM_MAX_PENDING   65536

typedef struct _EXT2_TRIM_REQUEST {
    DEVICE_MANAGE_DATA_SET_ATTRIBUTES   Attributes;
    DECLSPEC_ALIGN(8)
    DEVICE_DATA_SET_RANGE               Ranges[EXT2_TRIM_RANGES];
} EXT2_TRIM_REQUEST, *PEXT2_TRIM_REQUEST;

/* a request, and its place in Trim.Requests */
typedef struct _EXT2_TRIM_WORK {
    LIST_ENTRY                          Link;
    ULONGLONG                           Blocks;
    ULONG                               Count;
    DECLSPEC_ALIGN(8)
    EXT2_TRIM_REQUEST                   Request;
} EXT2_TRIM_WORK, *PEXT2_TRIM_WORK;

static IO_WORKITEM_ROUTINE Ext2TrimWorker;

/* FUNCTIONS ***************************************************************/

/* Same setting as for NTFS: fsutil behavior set DisableDeleteNotify 1. It can
   be changed at any time without a restart, so this is called regularly. */
VOID
Ext2TrimReadSetting(VOID)
{
    RTL_QUERY_REGISTRY_TABLE    QueryTable[2];
    ULONG                       Disabled = 0;

    RtlZeroMemory(QueryTable, sizeof(QueryTable));
    QueryTable[0].Flags = RTL_QUERY_REGISTRY_DIRECT |
                          RTL_QUERY_REGISTRY_TYPECHECK;
    QueryTable[0].Name = L"DisableDeleteNotification";
    QueryTable[0].EntryContext = &Disabled;
    QueryTable[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) |
                                REG_NONE;

    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_CONTROL, L"FileSystem",
                                           QueryTable, NULL, NULL))) {
        Disabled = 0;
    }

    Ext2Global->TrimDisabled = (Disabled != 0);
}

/* Called when the volume is mounted: does the device want to know ? */
VOID
Ext2TrimSetup(IN PEXT2_VCB Vcb)
{
    STORAGE_PROPERTY_QUERY      Query;
    DEVICE_TRIM_DESCRIPTOR      Trim;
    PARTITION_INFORMATION_EX    Partition;
    ULONG                       Size = sizeof(Trim);
    NTSTATUS                    Status;

    Vcb->TrimEnabled = Vcb->TrimFailed = FALSE;

    Ext2TrimReadSetting();

    RtlZeroMemory(&Query, sizeof(Query));
    RtlZeroMemory(&Trim, sizeof(Trim));
    Query.PropertyId = StorageDeviceTrimProperty;
    Query.QueryType = PropertyStandardQuery;

    Status = Ext2DiskIoControl(Vcb->TargetDeviceObject,
                               IOCTL_STORAGE_QUERY_PROPERTY,
                               &Query, sizeof(Query),
                               &Trim, &Size);

    if (NT_SUCCESS(Status) && Size >= sizeof(Trim) && Trim.TrimEnabled) {
        Size = sizeof(Partition);
        Status = Ext2DiskIoControl(Vcb->TargetDeviceObject,
                                   IOCTL_DISK_GET_PARTITION_INFO_EX,
                                   NULL, 0, &Partition, &Size);
        if (NT_SUCCESS(Status)) {
            Vcb->Trim.Offset = Partition.StartingOffset.QuadPart;
        }

        Vcb->Trim.WorkItem = IoAllocateWorkItem(Vcb->DeviceObject);
        Vcb->TrimEnabled = (Vcb->Trim.WorkItem != NULL);
    }

    DEBUG(DL_INF, ("Ext2TrimSetup: Status=%xh TrimEnabled=%u\n",
                   Status, Vcb->TrimEnabled));
}

/* May raise an exception if there is not enough memory */
VOID
Ext2TrimInitialize(IN PEXT2_VCB Vcb)
{
    PEXT2_TRIM  Trim = &Vcb->Trim;

    RtlZeroMemory(Trim, sizeof(EXT2_TRIM));

    InitializeListHead(&Trim->Requests);
    KeInitializeEvent(&Trim->Done, NotificationEvent, FALSE);
    FsRtlInitializeLargeMcb(&Trim->Pending, PagedPool);
}

static VOID
Ext2TrimWaitDone(
    IN PEXT2_VCB    Vcb,
    IN ULONG        Milliseconds
)
{
    LARGE_INTEGER   Timeout;

    Timeout.QuadPart = (LONGLONG)-10 * 1000 * Milliseconds;
    KeWaitForSingleObject(&Vcb->Trim.Done, Executive, KernelMode, FALSE,
                          &Timeout);
}

VOID
Ext2TrimDestroy(IN PEXT2_VCB Vcb)
{
    PEXT2_TRIM  Trim = &Vcb->Trim;

    /* only possible if the device was removed */
    while (Trim->Workers != 0) {
        Ext2TrimWaitDone(Vcb, 10);
    }
    ASSERT(IsListEmpty(&Trim->Requests));

    if (Trim->WorkItem) {
        IoFreeWorkItem(Trim->WorkItem);
        Trim->WorkItem = NULL;
    }
    FsRtlUninitializeLargeMcb(&Trim->Pending);
}

/* Can a request begin ? Vcb->MetaBlock must be held. */
static BOOLEAN
Ext2TrimIsAllowed(IN PEXT2_VCB Vcb)
{
    return (Vcb->TrimEnabled && !Vcb->TrimFailed &&
            !Ext2Global->TrimDisabled && Vcb->Trim.Suspended == 0 &&
            IsMounted(Vcb) && !IsVcbReadOnly(Vcb) &&
            !FlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING | VCB_VOLUME_LOCKED |
                                VCB_DEVICE_REMOVED));
}

/* How many blocks can be added to the requests ? The others are kept for the
   files that are written meanwhile. Vcb->MetaBlock must be held. */
static ULONGLONG
Ext2TrimQueryLimit(IN PEXT2_VCB Vcb)
{
    ULONGLONG   Free = ext3_free_blocks_count(SUPER_BLOCK);

    if (IsVcbJournaling(Vcb)) {
        Free -= min(Free, Vcb->Journal.FreedBlocks);
    }
    Free = (Free + 1) / 2;

    return Free - min(Free, Vcb->Trim.Blocks);
}

static VOID
Ext2TrimRemoveBlocks(
    IN PLARGE_MCB   Mcb,
    IN ULONGLONG    Block,
    IN ULONGLONG    Number
)
{
    __try {
        FsRtlRemoveLargeMcbEntry(Mcb, (LONGLONG)Block + 1, (LONGLONG)Number);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* not enough memory to split a run: forget all of them, since these
           blocks must not be trimmed */
        Ext2ClearAllExtents(Mcb);
    }
}

/* Blocks are being allocated. Vcb->MetaBlock must be held exclusive. */
VOID
Ext2TrimForget(
    IN PEXT2_VCB    Vcb,
    IN ULONG        Block,
    IN ULONG        Number
)
{
    if (Vcb->Journal.FreedBlocks && !IsVcbJournaling(Vcb)) {
        Ext2TrimRemoveBlocks(&Vcb->Journal.Freed, Block, Number);
    }
    Ext2TrimRemoveBlocks(&Vcb->Trim.Pending, Block, Number);
}

/* Set the bits of the blocks that are being trimmed in the copy of a block
   bitmap that starts with First. Vcb->MetaBlock must be held exclusive. */
VOID
Ext2TrimHideRequests(
    IN PEXT2_VCB    Vcb,
    IN ULONG        First,
    IN PRTL_BITMAP  Bitmap
)
{
    PLIST_ENTRY             Link;
    PEXT2_TRIM_WORK         Work;
    PDEVICE_DATA_SET_RANGE  Range;
    ULONGLONG               Start, End;
    ULONGLONG               Last = (ULONGLONG)First + Bitmap->SizeOfBitMap;
    ULONG                   i;

    for (Link = Vcb->Trim.Requests.Flink; Link != &Vcb->Trim.Requests;
         Link = Link->Flink) {

        Work = CONTAINING_RECORD(Link, EXT2_TRIM_WORK, Link);

        for (i = 0; i < Work->Count; i++) {
            Range = &Work->Request.Ranges[i];
            Start = (ULONGLONG)Range->StartingOffset >> BLOCK_BITS;
            End = Start + (Range->LengthInBytes >> BLOCK_BITS);
            Start = max(Start, First);
            End = min(End, Last);
            if (Start < End) {
                RtlSetBits(Bitmap, (ULONG)(Start - First), (ULONG)(End - Start));
            }
        }
    }
}

/* Does a block follow the last one of the request ? */
static BOOLEAN
Ext2TrimIsNext(
    IN PEXT2_VCB        Vcb,
    IN PEXT2_TRIM_WORK  Work,
    IN ULONGLONG        Block
)
{
    PDEVICE_DATA_SET_RANGE  Range;

    if (Work->Count == 0) {
        return FALSE;
    }
    Range = &Work->Request.Ranges[Work->Count - 1];

    return ((ULONGLONG)Range->StartingOffset + Range->LengthInBytes ==
            Block << BLOCK_BITS);
}

/* Add free blocks to a request, after those that it already has. From now on
   they can't be allocated, so Vcb->MetaBlock must be held exclusive until
   Ext2TrimBegin was called. */
static VOID
Ext2TrimAdd(
    IN PEXT2_VCB            Vcb,
    IN OUT PEXT2_TRIM_WORK  Work,
    IN ULONGLONG            Block,
    IN ULONGLONG            Number
)
{
    PDEVICE_DATA_SET_RANGE  Range = &Work->Request.Ranges[Work->Count];

    Work->Blocks += Number;

    /* the free blocks at the end of a group can go on in the next one */
    if (Ext2TrimIsNext(Vcb, Work, Block)) {
        Range[-1].LengthInBytes += Number << BLOCK_BITS;
        return;
    }

    ASSERT(Work->Count < EXT2_TRIM_RANGES);

    Range->StartingOffset = (LONGLONG)(Block << BLOCK_BITS);
    Range->LengthInBytes = Number << BLOCK_BITS;

    Work->Count++;
}

/* A request ends before block End, but the blocks after it are or can be free
   too. Leave the last part of a unit to the next request, which will cover all of
   it. Returns the block after the request. */
static ULONGLONG
Ext2TrimAlignEnd(
    IN PEXT2_VCB            Vcb,
    IN OUT PEXT2_TRIM_WORK  Work,
    IN ULONGLONG            End
)
{
    PDEVICE_DATA_SET_RANGE  Range;
    LONGLONG                Aligned;
    ULONGLONG               Number;

    if (!Ext2TrimIsNext(Vcb, Work, End)) {
        return End;
    }
    Range = &Work->Request.Ranges[Work->Count - 1];

    Aligned = (LONGLONG)(End << BLOCK_BITS) + Vcb->Trim.Offset;
    Aligned &= ~(LONGLONG)(EXT2_TRIM_UNIT - 1);
    Aligned -= Vcb->Trim.Offset;

    /* nothing would be left, or the volume isn't aligned to its blocks */
    if (Aligned <= Range->StartingOffset || (Aligned & (BLOCK_SIZE - 1))) {
        return End;
    }

    Number = End - ((ULONGLONG)Aligned >> BLOCK_BITS);
    Range->LengthInBytes -= Number << BLOCK_BITS;
    Work->Blocks -= Number;

    return End - Number;
}

static VOID
Ext2TrimBegin(
    IN PEXT2_VCB        Vcb,
    IN PEXT2_TRIM_WORK  Work
)
{
    ULONG   i;

    /* they must not be trimmed twice: the end of the first request would allow
       to allocate them */
    for (i = 0; i < Work->Count; i++) {
        Ext2TrimRemoveBlocks(&Vcb->Trim.Pending,
                             (ULONGLONG)Work->Request.Ranges[i].StartingOffset
                                        >> BLOCK_BITS,
                             Work->Request.Ranges[i].LengthInBytes
                                        >> BLOCK_BITS);
    }

    InsertTailList(&Vcb->Trim.Requests, &Work->Link);
    Vcb->Trim.Blocks += Work->Blocks;
}

/* Trim what is in Trim.Pending. Vcb->MetaBlock must be held exclusive. */
static VOID
Ext2TrimStart(IN PEXT2_VCB Vcb)
{
    PEXT2_TRIM  Trim = &Vcb->Trim;

    if (Trim->Queued || !Ext2TrimIsAllowed(Vcb) ||
        FsRtlNumberOfRunsInLargeMcb(&Trim->Pending) == 0) {
        return;
    }

    /* the Vcb must stay valid until the end of Ext2TrimWorker */
    Trim->Queued = TRUE;
    InterlockedIncrement(&Trim->Workers);
    Ext2ReferXcb(&Vcb->ReferenceCount);
    IoQueueWorkItem(Trim->WorkItem, Ext2TrimWorker, DelayedWorkQueue, Vcb);
}

/* Send a request that began, and wait for its end. No lock may be held. */
static BOOLEAN
Ext2TrimSend(
    IN PEXT2_VCB        Vcb,
    IN PEXT2_TRIM_WORK  Work
)
{
    PDEVICE_MANAGE_DATA_SET_ATTRIBUTES  Attributes = &Work->Request.Attributes;
    NTSTATUS                            Status;

    ASSERT(!ExIsResourceAcquiredSharedLite(&Ext2Global->Resource));
    ASSERT(!ExIsResourceAcquiredSharedLite(&Vcb->Journal.Lock));
    ASSERT(!ExIsResourceAcquiredSharedLite(&Vcb->MainResource));
    ASSERT(!ExIsResourceAcquiredSharedLite(&Vcb->MetaBlock));

    RtlZeroMemory(Attributes, sizeof(*Attributes));
    Attributes->Size = sizeof(*Attributes);
    Attributes->Action = DeviceDsmAction_Trim;
    Attributes->Flags = DEVICE_DSM_FLAG_TRIM_NOT_FS_ALLOCATED;
    Attributes->DataSetRangesOffset = FIELD_OFFSET(EXT2_TRIM_REQUEST, Ranges);
    Attributes->DataSetRangesLength = Work->Count *
                                      sizeof(DEVICE_DATA_SET_RANGE);

    /* this waits for the end of the request, so the blocks can be used again
       as soon as it returns */
    Status = Ext2DiskIoControl(Vcb->TargetDeviceObject,
                               IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES,
                               &Work->Request,
                               Attributes->DataSetRangesOffset +
                               Attributes->DataSetRangesLength,
                               NULL, NULL);

    if (!NT_SUCCESS(Status)) {
        /* don't try again until the next mount */
        DbgPrint("Ext2Fsd: TRIM failed (%xh), it won't be used.\n", Status);
        Vcb->TrimFailed = TRUE;
    }

    ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);
    RemoveEntryList(&Work->Link);
    Vcb->Trim.Blocks -= Work->Blocks;
    /* Ext2TrimWorker could have stopped because of the limit */
    Ext2TrimStart(Vcb);
    ExReleaseResourceLite(&Vcb->MetaBlock);

    KeSetEvent(&Vcb->Trim.Done, 0, FALSE);

    return NT_SUCCESS(Status);
}

/* Choose the blocks of the next request in Trim.Pending. Vcb->MetaBlock must be
   held exclusive. */
static VOID
Ext2TrimTakePending(
    IN PEXT2_VCB        Vcb,
    OUT PEXT2_TRIM_WORK Work
)
{
    ULONGLONG   Limit = Ext2TrimQueryLimit(Vcb);
    LONGLONG    Vbn, Lbn, Length;
    ULONG       Index;

    Work->Count = 0;
    Work->Blocks = 0;

    for (Index = 0;
         Work->Count < EXT2_TRIM_RANGES && Work->Blocks < Limit &&
         FsRtlGetNextLargeMcbEntry(&Vcb->Trim.Pending, Index,
                                   &Vbn, &Lbn, &Length);
         Index++) {

        /* Vbn is the block number plus 1, Lbn is -1 for what isn't there */
        if (Lbn == -1 || Vbn <= 0 || Length <= 0) {
            continue;
        }

        if ((ULONGLONG)Length > Limit - Work->Blocks) {
            Length = (LONGLONG)(Limit - Work->Blocks);
            Ext2TrimAdd(Vcb, Work, Vbn - 1, Length);
            Ext2TrimAlignEnd(Vcb, Work, Vbn - 1 + Length);
            break;
        }
        Ext2TrimAdd(Vcb, Work, Vbn - 1, Length);
    }
}

static VOID
Ext2TrimWorker(
    IN PDEVICE_OBJECT   DeviceObject,
    IN PVOID            Context
)
{
    PEXT2_VCB       Vcb = (PEXT2_VCB)Context;
    PEXT2_TRIM_WORK Work;
    BOOLEAN         bBegun;

    UNREFERENCED_PARAMETER(DeviceObject);

    Work = Ext2AllocatePool(PagedPool, sizeof(EXT2_TRIM_WORK), EXT2_TRIM_MAGIC);

    FsRtlEnterFileSystem();

    do {
        bBegun = FALSE;

        ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);
        if (Work && Ext2TrimIsAllowed(Vcb)) {
            Ext2TrimTakePending(Vcb, Work);
            if (Work->Count) {
                Ext2TrimBegin(Vcb, Work);
                bBegun = TRUE;
            }
        }
        if (!bBegun) {
            /* Ext2TrimStart will start another one if needed */
            Vcb->Trim.Queued = FALSE;
        }
        ExReleaseResourceLite(&Vcb->MetaBlock);

        if (bBegun) {
            Ext2TrimSend(Vcb, Work);
        }
    } while (bBegun);

    FsRtlExitFileSystem();

    if (Work) {
        Ext2FreePool(Work, EXT2_TRIM_MAGIC);
    }

    /* The Vcb can be destroyed now. Its memory stays valid until this function
       returns, because the work item has a reference to the device object. */
    Ext2DerefXcb(&Vcb->ReferenceCount);
    InterlockedDecrement(&Vcb->Trim.Workers);
    KeSetEvent(&Vcb->Trim.Done, 0, FALSE);
    if (!IsMounted(Vcb)) {
        KeSetEvent(&Ext2Global->FcbReaper.Wait, 0, FALSE);
    }
}

/* Wait until no request is in progress. Gives up after some time if Tries isn't
   0, a try lasts at most 100 ms. */
static VOID
Ext2TrimWaitIdle(
    IN PEXT2_VCB    Vcb,
    IN ULONG        Tries
)
{
    BOOLEAN bIdle;
    ULONG   i;

    for (i = 0; Tries == 0 || i < Tries; i++) {

        KeClearEvent(&Vcb->Trim.Done);

        ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);
        bIdle = (Vcb->Trim.Workers == 0 && IsListEmpty(&Vcb->Trim.Requests));
        ExReleaseResourceLite(&Vcb->MetaBlock);

        if (bIdle || IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED)) {
            break;
        }
        Ext2TrimWaitDone(Vcb, 100);
    }
}

/* Wait for the end of a request, at most 100 ms */
VOID
Ext2TrimWaitRequest(IN PEXT2_VCB Vcb)
{
    BOOLEAN bIdle;

    KeClearEvent(&Vcb->Trim.Done);

    ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);
    bIdle = IsListEmpty(&Vcb->Trim.Requests);
    ExReleaseResourceLite(&Vcb->MetaBlock);

    if (!bIdle) {
        Ext2TrimWaitDone(Vcb, 100);
    }
}

/* No request is in progress afterwards, until Ext2TrimResume is called. The
   caller should not hold a lock that is needed to modify files. */
VOID
Ext2TrimSuspend(IN PEXT2_VCB Vcb)
{
    InterlockedIncrement(&Vcb->Trim.Suspended);
    if (Vcb->TrimEnabled) {
        Ext2TrimWaitIdle(Vcb, 0);
    }
}

VOID
Ext2TrimResume(IN PEXT2_VCB Vcb)
{
    if (InterlockedDecrement(&Vcb->Trim.Suspended) == 0 && Vcb->TrimEnabled) {
        ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);
        Ext2TrimStart(Vcb);
        ExReleaseResourceLite(&Vcb->MetaBlock);
    }
}

/* The volume is going to be locked or dismounted: trim what was deleted just
   before. The caller must not hold any lock. */
VOID
Ext2TrimFinish(IN PEXT2_VCB Vcb)
{
    if (!Vcb->TrimEnabled || IsVcbReadOnly(Vcb) ||
        FlagOn(Vcb->Flags, VCB_VOLUME_LOCKED | VCB_DEVICE_REMOVED)) {
        return;
    }

    Ext2JournalSync(Vcb, FALSE);
    Ext2TrimWaitIdle(Vcb, 50);
}

/* The volume was just locked. Its new owner can write anywhere, so nothing that
   was free before can be trimmed any more. */
VOID
Ext2TrimLocked(IN PEXT2_VCB Vcb)
{
    if (!Vcb->TrimEnabled) {
        return;
    }

    Ext2TrimSuspend(Vcb);

    ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);
    Ext2ClearAllExtents(&Vcb->Trim.Pending);
    ExReleaseResourceLite(&Vcb->MetaBlock);

    Ext2TrimResume(Vcb);
}

/* Move the blocks of Journal.Freed to Trim.Pending. Journal.Lock must be held
   exclusive, and the metadata must have been written and flushed. The caller
   clears the list afterwards. */
VOID
Ext2TrimFreed(IN PEXT2_VCB Vcb)
{
    LONGLONG    Vbn, Lbn, Length;
    ULONG       Index;
    BOOLEAN     rc = TRUE;

    ASSERT(ExIsResourceAcquiredExclusiveLite(&Vcb->Journal.Lock));

    if (!Vcb->TrimEnabled || Vcb->TrimFailed || Ext2Global->TrimDisabled ||
        Vcb->Journal.FreedBlocks == 0 || IsVcbReadOnly(Vcb) ||
        FlagOn(Vcb->Flags, VCB_VOLUME_LOCKED | VCB_DEVICE_REMOVED)) {
        return;
    }

    ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);

    for (Index = 0;
         rc && FsRtlGetNextLargeMcbEntry(&Vcb->Journal.Freed, Index,
                                         &Vbn, &Lbn, &Length);
         Index++) {

        if (Lbn == -1 || Vbn <= 0 || Length <= 0) {
            continue;
        }

        __try {
            rc = FsRtlAddLargeMcbEntry(&Vcb->Trim.Pending, Vbn, Vbn, Length);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            rc = FALSE;
        }
    }

    /* the device could be too slow */
    if (FsRtlNumberOfRunsInLargeMcb(&Vcb->Trim.Pending) >
        EXT2_TRIM_MAX_PENDING) {
        Ext2ClearAllExtents(&Vcb->Trim.Pending);
    }

    Ext2TrimStart(Vcb);

    ExReleaseResourceLite(&Vcb->MetaBlock);
}

/* Same as what a commit does with the freed blocks, for the volumes without a
   journal. The metadata was just written, with Journal.Lock and
   Vcb->MainResource held exclusive. */
VOID
Ext2TrimWithoutJournal(IN PEXT2_VCB Vcb)
{
    ASSERT(!IsVcbJournaling(Vcb));

    /* some blocks were in use and could not be written, try again later */
    if (!Ext2IsMetadataWritten(Vcb)) {
        return;
    }

    if (!NT_SUCCESS(Ext2FlushDisk(Vcb))) {
        return;
    }

    Ext2TrimFreed(Vcb);

    ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);
    Ext2ClearAllExtents(&Vcb->Journal.Freed);
    Vcb->Journal.FreedBlocks = 0;
    ExReleaseResourceLite(&Vcb->MetaBlock);
}

/* Copy the block bitmap of a group, after checking that it can be trusted.
   Vcb->MetaBlock must be held exclusive. */
static NTSTATUS
Ext2TrimLoadBitmap(
    IN PEXT2_VCB    Vcb,
    IN ULONG        Group,
    OUT PULONG      Buffer,
    OUT PRTL_BITMAP Bitmap
)
{
    struct super_block     *sb = &Vcb->sb;
    PEXT2_GROUP_DESC        gd;
    struct buffer_head     *gb = NULL;
    struct buffer_head     *bh = NULL;
    struct buffer_head      Copy = {0};
    ULONG                   Length = BLOCKS_PER_GROUP;
    NTSTATUS                Status = STATUS_SUCCESS;

    if (Group == Vcb->sbi.s_groups_count - 1) {
        Length = (ULONG)(TOTAL_BLOCKS - EXT2_FIRST_DATA_BLOCK -
                         (ULONGLONG)Group * BLOCKS_PER_GROUP);
    }

    gd = ext4_get_group_desc(sb, Group, &gb);
    if (!gd) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (!ext4_group_desc_csum_verify(sb, Group, gd)) {
        Status = STATUS_DISK_CORRUPT_ERROR;
        goto errorout;
    }

    if (gd->bg_flags & cpu_to_le16(EXT4_BG_BLOCK_UNINIT)) {

        /* there is no bitmap on the disk yet. Only the copy is initialized. */
        RtlZeroMemory(Buffer, BLOCK_SIZE);
        Copy.b_data = (PVOID)Buffer;
        Copy.b_size = BLOCK_SIZE;
        ext4_init_block_bitmap(sb, &Copy, Group, gd);

    } else {

        bh = sb_bread(sb, ext4_block_bitmap(sb, gd));
        if (!bh) {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto errorout;
        }
        if (!ext4_block_bitmap_csum_verify(sb, Group, gd, bh)) {
            DbgPrint("Ext2Fsd: wrong bitmap checksum in group %u.\n", Group);
            Status = STATUS_DISK_CORRUPT_ERROR;
            goto errorout;
        }
        RtlCopyMemory(Buffer, bh->b_data, BLOCK_SIZE);
    }

    /* same check as on Linux */
    RtlInitializeBitMap(Bitmap, Buffer, Length);
    if (RtlNumberOfClearBits(Bitmap) != ext4_free_blks_count(sb, gd)) {
        DbgPrint("Ext2Fsd: wrong number of free blocks in group %u.\n", Group);
        Status = STATUS_DISK_CORRUPT_ERROR;
        goto errorout;
    }

    /* the disk still refers to these, or they are already being trimmed */
    if (IsVcbHidingBlocks(Vcb)) {
        Ext2JournalHideFreed(Vcb, Group * BLOCKS_PER_GROUP +
                                  EXT2_FIRST_DATA_BLOCK, Bitmap);
    }

errorout:

    if (bh)
        fini_bh(&bh);
    if (gb)
        fini_bh(&gb);

    return Status;
}

/* Begin a request for the free blocks in the range [*Next, End) of the volume,
   and move *Next after what was handled. The caller stops at End, bMore tells if
   it's not the end of what has to be trimmed. Journal.Lock must be held
   exclusive. */
static NTSTATUS
Ext2TrimChooseFree(
    IN PEXT2_VCB        Vcb,
    IN OUT PULONGLONG   Next,
    IN ULONGLONG        End,
    IN BOOLEAN          bMore,
    IN ULONGLONG        Minimum,
    OUT PEXT2_TRIM_WORK Work,
    IN PULONG           Buffer
)
{
    RTL_BITMAP  Bitmap;
    ULONGLONG   First, Limit, Block = *Next;
    ULONG       Group, From, To, Index, Number;
    BOOLEAN     bFull = FALSE;
    NTSTATUS    Status = STATUS_SUCCESS;

    Work->Count = 0;
    Work->Blocks = 0;

    /* no block can be allocated while this is held */
    ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);

    /* as for a volume that is locked, see Ext2TrimSuspend */
    if (!Ext2TrimIsAllowed(Vcb)) {
        Status = STATUS_DEVICE_BUSY;
        goto errorout;
    }

    /* too many free blocks are already in use by requests */
    Limit = Ext2TrimQueryLimit(Vcb);
    if (Limit == 0 && !IsListEmpty(&Vcb->Trim.Requests)) {
        Status = STATUS_DEVICE_BUSY;
        goto errorout;
    }
    Limit = max(Limit, 1);

    while (Block < End && !bFull) {

        Group = 0;
        if (Block > EXT2_FIRST_DATA_BLOCK) {
            Group = (ULONG)((Block - EXT2_FIRST_DATA_BLOCK) / BLOCKS_PER_GROUP);
        }
        First = (ULONGLONG)Group * BLOCKS_PER_GROUP + EXT2_FIRST_DATA_BLOCK;
        if (First >= End) {
            Block = End;
            break;
        }

        Status = Ext2TrimLoadBitmap(Vcb, Group, Buffer, &Bitmap);
        if (!NT_SUCCESS(Status)) {
            goto errorout;
        }

        From = (Block > First) ? (ULONG)(Block - First) : 0;
        To = (ULONG)min(Bitmap.SizeOfBitMap, End - First);

        while (From < To) {
            Number = RtlFindNextForwardRunClear(&Bitmap, From, &Index);
            if (Number == 0 || Index >= To) {
                From = To;
                break;
            }
            Number = min(Number, To - Index);
            From = Index + Number;
            if (Number < Minimum) {
                continue;
            }
            if (Work->Blocks >= Limit ||
                (Work->Count == EXT2_TRIM_RANGES &&
                 !Ext2TrimIsNext(Vcb, Work, First + Index))) {
                From = Index;
                bFull = TRUE;
                break;
            }
            if (Number > Limit - Work->Blocks) {
                Number = (ULONG)(Limit - Work->Blocks);
                From = Index + Number;
                bFull = TRUE;
            }
            Ext2TrimAdd(Vcb, Work, First + Index, Number);
            if (bFull) {
                break;
            }
        }

        if (bFull) {
            Block = First + From;
        } else {
            Block = min(End, First + BLOCKS_PER_GROUP);
        }
    }

    if (bFull || bMore) {
        Block = Ext2TrimAlignEnd(Vcb, Work, Block);
    }

    if (Work->Count) {
        Ext2TrimBegin(Vcb, Work);
    }
    *Next = Block;

errorout:

    ExReleaseResourceLite(&Vcb->MetaBlock);

    if (!NT_SUCCESS(Status)) {
        Work->Count = 0;
    }

    return Status;
}

/* Can the free space of the volume be trimmed ? Journal.Lock must be held. */
static NTSTATUS
Ext2TrimCheckVolume(IN PEXT2_VCB Vcb)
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
    if (IsVcbReadOnly(Vcb)) {
        return STATUS_MEDIA_WRITE_PROTECTED;
    }
    if (!Vcb->TrimEnabled || Vcb->TrimFailed || Ext2Global->TrimDisabled) {
        return STATUS_NOT_SUPPORTED;
    }

    /* without a journal, nothing tells if the volume was removed while being
       written. In that case, blocks of files could be free in the bitmaps. */
    if (!IsVcbJournaling(Vcb)) {
        return STATUS_JOURNAL_NOT_ACTIVE;
    }

    /* e2fsck is needed before the bitmaps can be trusted */
    if (IsFlagOn(Vcb->SuperBlock->s_state, EXT4_ERROR_FS) ||
        !IsFlagOn(Vcb->SuperBlock->s_state, EXT4_VALID_FS)) {
        return STATUS_DISK_CORRUPT_ERROR;
    }

    return STATUS_SUCCESS;
}

/* FSCTL_EXT2_TRIM_FREE_SPACE, see common.h */
NTSTATUS
Ext2TrimFreeSpace(IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIRP                        Irp = IrpContext->Irp;
    PEXTENDED_IO_STACK_LOCATION IrpSp;
    PEXT2_VCB                   Vcb;
    PEXT2_FCBVCB                Xcb;
    EXT2_TRIM_INPUT             Input;
    PEXT2_TRIM_OUTPUT           Output;
    PEXT2_TRIM_WORK             Work = NULL;
    PULONG                      Buffer = NULL;
    ULONGLONG                   Start, End, Next, Last, Unit, Trimmed = 0;
    BOOLEAN                     bMore;
    ULONG                       Tries = 0;
    NTSTATUS                    Status = STATUS_SUCCESS;

    __try {

        if (IsExt2FsDevice(IrpContext->DeviceObject)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            __leave;
        }

        /* only on the volume, and for an administrator */
        Vcb = (PEXT2_VCB)IrpContext->DeviceObject->DeviceExtension;
        Xcb = (PEXT2_FCBVCB)IrpContext->FileObject->FsContext;
        if (Xcb == NULL || Xcb->Identifier.Type != EXT2VCB) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }
        if (!SeSinglePrivilegeCheck(
                    RtlConvertLongToLuid(SE_MANAGE_VOLUME_PRIVILEGE),
                    Irp->RequestorMode)) {
            Status = STATUS_ACCESS_DENIED;
            __leave;
        }

        IrpSp = (PEXTENDED_IO_STACK_LOCATION)IoGetCurrentIrpStackLocation(Irp);
        if (Irp->AssociatedIrp.SystemBuffer == NULL ||
            IrpSp->Parameters.FileSystemControl.InputBufferLength < sizeof(Input) ||
            IrpSp->Parameters.FileSystemControl.OutputBufferLength < sizeof(*Output)) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        /* the same buffer is used for the output */
        Input = *(PEXT2_TRIM_INPUT)Irp->AssociatedIrp.SystemBuffer;
        Output = (PEXT2_TRIM_OUTPUT)Irp->AssociatedIrp.SystemBuffer;

        if (Input.StartingLcn < 0 || Input.ClusterCount < 0 ||
            Input.MinimumClusters < 0) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }

        Start = (ULONGLONG)Input.StartingLcn;
        if (Start >= TOTAL_BLOCKS) {
            Status = STATUS_INVALID_PARAMETER;
            __leave;
        }
        End = Start + min((ULONGLONG)Input.ClusterCount, TOTAL_BLOCKS - Start);
        Next = Start;

        Work = Ext2AllocatePool(PagedPool, sizeof(EXT2_TRIM_WORK),
                                EXT2_TRIM_MAGIC);
        Buffer = Ext2AllocatePool(PagedPool, BLOCK_SIZE, EXT2_TRIM_MAGIC);
        if (Work == NULL || Buffer == NULL) {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            __leave;
        }

        Ext2TrimReadSetting();

        /* what was deleted is already being trimmed */
        Ext2TrimWaitIdle(Vcb, 50);

        Last = min(End, Start + (ULONGLONG)EXT2_TRIM_MAX_GROUPS *
                                BLOCKS_PER_GROUP);
        Unit = EXT2_TRIM_UNIT >> BLOCK_BITS;

        while (TRUE) {

            Work->Count = 0;
            bMore = FALSE;

            /* no operation can be in progress: a block must not be trimmed
               between its allocation and its use, or while a bitmap is being
               initialized. Other threads can work during the request. */
            ExAcquireResourceExclusiveLite(&Vcb->Journal.Lock, TRUE);

            Status = Ext2TrimCheckVolume(Vcb);
            if (NT_SUCCESS(Status) && Next < Last) {
                bMore = (Last < End);
                Status = Ext2TrimChooseFree(Vcb, &Next, Last, bMore,
                                            max(Input.MinimumClusters, 1),
                                            Work, Buffer);
            }

            ExReleaseResourceLite(&Vcb->Journal.Lock);

            if (Status == STATUS_DEVICE_BUSY && ++Tries <= 300) {
                Ext2Sleep(10);
                continue;
            }
            if (!NT_SUCCESS(Status)) {
                break;
            }
            Tries = 0;

            if (Work->Count) {
                if (!Ext2TrimSend(Vcb, Work)) {
                    Status = STATUS_NOT_SUPPORTED;
                    break;
                }
                Trimmed += Work->Blocks;
            }

            /* the next call goes on from the last whole unit */
            if (Next >= Last || (bMore && Next + Unit > Last)) {
                break;
            }
        }

        if (NT_SUCCESS(Status)) {
            Output->NextLcn = (LONGLONG)Next;
            Output->TrimmedClusters = (LONGLONG)Trimmed;
            Irp->IoStatus.Information = sizeof(*Output);
        }

    } __finally {

        if (Work) {
            Ext2FreePool(Work, EXT2_TRIM_MAGIC);
        }
        if (Buffer) {
            Ext2FreePool(Buffer, EXT2_TRIM_MAGIC);
        }

        if (!AbnormalTermination()) {
            Ext2CompleteIrpContext(IrpContext, Status);
        }
    }

    return Status;
}
