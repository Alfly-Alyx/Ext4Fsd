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

typedef struct _EXT2_TRIM_REQUEST {
    DEVICE_MANAGE_DATA_SET_ATTRIBUTES   Attributes;
    DECLSPEC_ALIGN(8)
    DEVICE_DATA_SET_RANGE               Ranges[EXT2_TRIM_RANGES];
} EXT2_TRIM_REQUEST, *PEXT2_TRIM_REQUEST;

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

/* Add a range to the request, and send it when it's full. Returns FALSE if the
   device refused it. */
static BOOLEAN
Ext2TrimAdd(
    IN PEXT2_VCB                Vcb,
    IN OUT PEXT2_TRIM_REQUEST   Request,
    IN OUT PULONG               Count,
    IN ULONGLONG                Block,
    IN ULONGLONG                Number
)
{
    BOOLEAN rc = TRUE;

    Request->Ranges[*Count].StartingOffset = (LONGLONG)(Block << BLOCK_BITS);
    Request->Ranges[*Count].LengthInBytes = Number << BLOCK_BITS;

    if (++(*Count) == EXT2_TRIM_RANGES) {
        rc = Ext2TrimSend(Vcb, Request, *Count);
        *Count = 0;
    }

    return rc;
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

    if (!Vcb->TrimEnabled || Vcb->TrimFailed || Ext2Global->TrimDisabled ||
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

        if (!Ext2TrimAdd(Vcb, Request, &Count, Vbn - 1, Length)) {
            break;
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
           blocks must not be trimmed. FSCTL_EXT2_TRIM_FREE_SPACE needs a
           complete list, so stop trimming. */
        Ext2ClearAllExtents(&Vcb->Journal.Freed);
        Vcb->TrimFailed = TRUE;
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

    /* the disk still refers to these */
    if (Vcb->Journal.FreedBlocks) {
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

/* Trim the free blocks of a group that are in the range [Start, End) of the
   volume. Journal.Lock must be held exclusive. */
static NTSTATUS
Ext2TrimGroup(
    IN PEXT2_VCB            Vcb,
    IN ULONG                Group,
    IN ULONGLONG            Start,
    IN ULONGLONG            End,
    IN ULONGLONG            Minimum,
    IN PEXT2_TRIM_REQUEST   Request,
    IN PULONG               Buffer,
    IN OUT PULONGLONG       Trimmed
)
{
    RTL_BITMAP  Bitmap;
    ULONGLONG   First, Blocks = 0;
    ULONG       From, To, Index, Number, Count = 0;
    BOOLEAN     rc = TRUE;
    NTSTATUS    Status;

    First = (ULONGLONG)Group * BLOCKS_PER_GROUP + EXT2_FIRST_DATA_BLOCK;

    /* no block can be allocated while this is held */
    ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);

    Status = Ext2TrimLoadBitmap(Vcb, Group, Buffer, &Bitmap);
    if (!NT_SUCCESS(Status)) {
        goto errorout;
    }

    From = (Start > First) ? (ULONG)(Start - First) : 0;
    To = (ULONG)min(Bitmap.SizeOfBitMap, End - First);

    while (rc && From < To) {
        Number = RtlFindNextForwardRunClear(&Bitmap, From, &Index);
        if (Number == 0 || Index >= To) {
            break;
        }
        Number = min(Number, To - Index);
        if (Number >= Minimum) {
            rc = Ext2TrimAdd(Vcb, Request, &Count, First + Index, Number);
            Blocks += Number;
        }
        From = Index + Number;
    }

    if (rc && Count > 0) {
        rc = Ext2TrimSend(Vcb, Request, Count);
    }

    if (rc) {
        *Trimmed += Blocks;
    } else {
        Status = STATUS_NOT_SUPPORTED;
    }

errorout:

    ExReleaseResourceLite(&Vcb->MetaBlock);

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
    PEXT2_TRIM_REQUEST          Request = NULL;
    PULONG                      Buffer = NULL;
    ULONGLONG                   Start, End, Next, Trimmed = 0;
    ULONG                       Group, i;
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

        Request = Ext2AllocatePool(PagedPool, sizeof(EXT2_TRIM_REQUEST),
                                   EXT2_TRIM_MAGIC);
        Buffer = Ext2AllocatePool(PagedPool, BLOCK_SIZE, EXT2_TRIM_MAGIC);
        if (Request == NULL || Buffer == NULL) {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            __leave;
        }

        Ext2TrimReadSetting();

        for (i = 0; i < EXT2_TRIM_MAX_GROUPS; i++) {

            /* no operation can be in progress: a block must not be trimmed
               between its allocation and its use, or while a bitmap is being
               initialized. Other threads can work between two groups. */
            ExAcquireResourceExclusiveLite(&Vcb->Journal.Lock, TRUE);

            Status = Ext2TrimCheckVolume(Vcb);
            if (NT_SUCCESS(Status) && Next < End) {
                Group = 0;
                if (Next > EXT2_FIRST_DATA_BLOCK) {
                    Group = (ULONG)((Next - EXT2_FIRST_DATA_BLOCK) /
                                    BLOCKS_PER_GROUP);
                }
                Status = Ext2TrimGroup(Vcb, Group, Next, End,
                                       max(Input.MinimumClusters, 1),
                                       Request, Buffer, &Trimmed);
                if (NT_SUCCESS(Status)) {
                    Next = min(End, ((ULONGLONG)Group + 1) * BLOCKS_PER_GROUP +
                                    EXT2_FIRST_DATA_BLOCK);
                }
            }

            ExReleaseResourceLite(&Vcb->Journal.Lock);

            if (!NT_SUCCESS(Status) || Next >= End) {
                break;
            }
        }

        if (NT_SUCCESS(Status)) {
            Output->NextLcn = (LONGLONG)Next;
            Output->TrimmedClusters = (LONGLONG)Trimmed;
            Irp->IoStatus.Information = sizeof(*Output);
        }

    } __finally {

        if (Request) {
            Ext2FreePool(Request, EXT2_TRIM_MAGIC);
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
