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
 *    - with a journal, a commit trims them once it has written everything to
 *      its final place. They can't be allocated until then.
 *    - without a journal, Ext2FlusherThread trims them after it has written all
 *      the metadata. The blocks that were allocated again in the meantime are
 *      removed from the list by Ext2NewBlock.
 *
 * In both cases Journal.Lock is held exclusive, so no operation that frees or
 * allocates blocks is in progress.
 *
 * Trimming is only a hint: when anything fails, the blocks are just forgotten.
 */

/* INCLUDES *****************************************************************/

#include <ext2fs.h>

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

#define EXT2_TRIM_MAGIC         'RT2E'

/* ranges that are given to the device at once */
#define EXT2_TRIM_RANGES        252

typedef struct _EXT2_TRIM_REQUEST {
    DEVICE_MANAGE_DATA_SET_ATTRIBUTES   Attributes;
    DECLSPEC_ALIGN(8)
    DEVICE_DATA_SET_RANGE               Ranges[EXT2_TRIM_RANGES];
} EXT2_TRIM_REQUEST, *PEXT2_TRIM_REQUEST;

/* FUNCTIONS ***************************************************************/

/* Same setting as for NTFS: fsutil behavior set DisableDeleteNotify 1 */
static BOOLEAN
Ext2IsTrimDisabledByUser(VOID)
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
        return FALSE;
    }

    return (Disabled != 0);
}

/* Called when the volume is mounted: does the device want to know ? */
VOID
Ext2TrimSetup(IN PEXT2_VCB Vcb)
{
    STORAGE_PROPERTY_QUERY      Query;
    DEVICE_TRIM_DESCRIPTOR      Trim;
    ULONG                       Size = sizeof(Trim);
    NTSTATUS                    Status;

    Vcb->TrimEnabled = Vcb->TrimFailed = FALSE;

    if (Ext2IsTrimDisabledByUser()) {
        return;
    }

    RtlZeroMemory(&Query, sizeof(Query));
    RtlZeroMemory(&Trim, sizeof(Trim));
    Query.PropertyId = StorageDeviceTrimProperty;
    Query.QueryType = PropertyStandardQuery;

    Status = Ext2DiskIoControl(Vcb->TargetDeviceObject,
                               IOCTL_STORAGE_QUERY_PROPERTY,
                               &Query, sizeof(Query),
                               &Trim, &Size);

    if (NT_SUCCESS(Status) && Size >= sizeof(Trim) && Trim.TrimEnabled) {
        Vcb->TrimEnabled = TRUE;
    }

    DEBUG(DL_INF, ("Ext2TrimSetup: Status=%xh TrimEnabled=%u\n",
                   Status, Vcb->TrimEnabled));
}

static BOOLEAN
Ext2TrimSend(
    IN PEXT2_VCB            Vcb,
    IN PEXT2_TRIM_REQUEST   Request,
    IN ULONG                Count
)
{
    PDEVICE_MANAGE_DATA_SET_ATTRIBUTES  Attributes = &Request->Attributes;
    NTSTATUS                            Status;

    RtlZeroMemory(Attributes, sizeof(*Attributes));
    Attributes->Size = sizeof(*Attributes);
    Attributes->Action = DeviceDsmAction_Trim;
    Attributes->Flags = DEVICE_DSM_FLAG_TRIM_NOT_FS_ALLOCATED;
    Attributes->DataSetRangesOffset = FIELD_OFFSET(EXT2_TRIM_REQUEST, Ranges);
    Attributes->DataSetRangesLength = Count * sizeof(DEVICE_DATA_SET_RANGE);

    /* this waits for the end of the request, so the blocks can be used again
       as soon as it returns */
    Status = Ext2DiskIoControl(Vcb->TargetDeviceObject,
                               IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES,
                               Request,
                               Attributes->DataSetRangesOffset +
                               Attributes->DataSetRangesLength,
                               NULL, NULL);

    if (!NT_SUCCESS(Status)) {
        /* don't try again until the next mount */
        DbgPrint("Ext2Fsd: TRIM failed (%xh), it won't be used.\n", Status);
        Vcb->TrimFailed = TRUE;
        return FALSE;
    }

    return TRUE;
}

/* Trim the blocks of Journal.Freed. Journal.Lock must be held exclusive, and
   the metadata must have been written and flushed. The caller clears the list
   afterwards. */
VOID
Ext2TrimFreed(IN PEXT2_VCB Vcb)
{
    PEXT2_TRIM_REQUEST  Request;
    LONGLONG            Vbn, Lbn, Length;
    ULONG               Index, Count = 0;

    ASSERT(ExIsResourceAcquiredExclusiveLite(&Vcb->Journal.Lock));

    if (!Vcb->TrimEnabled || Vcb->TrimFailed ||
        Vcb->Journal.FreedBlocks == 0 || IsVcbReadOnly(Vcb) ||
        IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED)) {
        return;
    }

    Request = Ext2AllocatePool(PagedPool, sizeof(EXT2_TRIM_REQUEST),
                               EXT2_TRIM_MAGIC);
    if (Request == NULL) {
        return;
    }

    /* no block can be allocated while this is held */
    ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);

    for (Index = 0;
         FsRtlGetNextLargeMcbEntry(&Vcb->Journal.Freed, Index,
                                   &Vbn, &Lbn, &Length);
         Index++) {

        /* Vbn is the block number plus 1, Lbn is -1 for what isn't freed */
        if (Lbn == -1 || Vbn <= 0 || Length <= 0) {
            continue;
        }

        Request->Ranges[Count].StartingOffset = (Vbn - 1) << BLOCK_BITS;
        Request->Ranges[Count].LengthInBytes = (ULONGLONG)Length << BLOCK_BITS;

        if (++Count == EXT2_TRIM_RANGES) {
            if (!Ext2TrimSend(Vcb, Request, Count)) {
                Count = 0;
                break;
            }
            Count = 0;
        }
    }

    if (Count > 0) {
        Ext2TrimSend(Vcb, Request, Count);
    }

    ExReleaseResourceLite(&Vcb->MetaBlock);

    Ext2FreePool(Request, EXT2_TRIM_MAGIC);
}

/* Blocks are being allocated again, on a volume without a journal.
   Vcb->MetaBlock must be held exclusive. */
VOID
Ext2TrimForget(
    IN PEXT2_VCB    Vcb,
    IN ULONG        Block,
    IN ULONG        Number
)
{
    __try {
        FsRtlRemoveLargeMcbEntry(&Vcb->Journal.Freed,
                                 (LONGLONG)Block + 1, Number);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* not enough memory to split a run: forget all of them, since these
           blocks must not be trimmed */
        Ext2ClearAllExtents(&Vcb->Journal.Freed);
    }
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
