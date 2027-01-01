/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             commit.c
 * PURPOSE:          Journaling of the metadata of ext3 and ext4 volumes
 * HOMEPAGE:         http://www.ext2fsd.com
 * UPDATE HISTORY:
 */

/*
 * How it works
 *
 * All the metadata is modified in the cache of the volume stream, and
 * Vcb->Extents records the ranges that differ from the disk. Everything that
 * was modified since the last commit is one transaction. A commit writes it
 *
 *    1. to the journal, with descriptor blocks,           then flushes,
 *    2. a commit block,                                   then flushes,
 *    3. to its final place on the disk,                   then flushes.
 *
 * If the machine stops before the end of 2, the transaction never happened. If
 * it stops later, Linux, e2fsck or Ext2RecoverJournal finish the work.
 *
 * When a file is closed on a device that can be unplugged, 3 is delayed until
 * the next regular commit, so that many small files don't need many writes at
 * the same places. Journal.Pending records what is only in the log. The blocks
 * freed in the meantime are not allocated again before 3, so a transaction that
 * is replayed can't overwrite anything else: revoke records are not needed.
 *
 * In the meantime, uncommitted metadata must not reach its final place:
 * when the memory manager writes a page of the volume stream, the modified
 * blocks are kept in memory (the stash) and given back if the page is read. The
 * same is done with the committed blocks that are only in the log.
 *
 * When the disk refuses a write or a flush, the journal is aborted and the volume
 * is read-only until it's mounted again: the disk could have lost what it had
 * accepted before, so another try could succeed without the data of the files.
 *
 * The lazy writer can be blocked by a modified page that stays pinned, as the
 * group descriptors do. So the cache of the volume is regularly cleaned by
 * Ext2FlushVcb, which needs Vcb->MainResource: never call it from a commit.
 *
 * The superblock is not written when only its counts changed, as Linux does:
 * they are computed again from the group descriptors at the next mount. It has
 * a checksum that Linux verifies before it replays the journal, so the volume
 * can't be mounted if the machine stops when half of it is written.
 *
 * When memory is missing, nothing is wrong with the disk: the commit tries again
 * for one second, and then leaves everything in memory for the next one. Once the
 * commit block is written, or before a dismount, it tries for ten seconds. The
 * requests to the disk don't need any memory (see Ext2JournalReserve).
 *
 * Blocks freed since 3 was last done are not allocated again before the next
 * time: the metadata on the disk still refers to them.
 *
 * Journal.Lock is held shared by whoever modifies the metadata, and exclusive
 * by a commit. It must be acquired before Vcb->MainResource and the Fcb locks,
 * except with ExAcquireSharedStarveExclusive, which can only wait for a commit
 * in progress. A commit never waits for these locks, nor for the pages of a
 * file, so never flush a file with Journal.Lock held exclusive.
 */

/* INCLUDES *****************************************************************/

#include <ext2fs.h>
#include <linux/jbd2.h>

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

#define EXT2_JOURNAL_MAGIC          'NJ2E'
#define EXT2_JOURNAL_STASH_MAGIC    'SJ2E'

#define EXT2_JOURNAL_BUFFER_SIZE    (256 * 1024)

/* commit when that much metadata was modified, even on a large journal */
#define EXT2_JOURNAL_MAX_DIRTY      (16 * 1024 * 1024)

/* for how long a commit tries again when memory is missing, in seconds */
#define EXT2_JOURNAL_RETRY          1
#define EXT2_JOURNAL_RETRY_LAST     10

/* commit when fewer blocks can be allocated without reusing freed ones */
#define EXT2_JOURNAL_MIN_FREE       2048

/* a modified part of the volume stream that must not be on the disk yet */
typedef struct _EXT2_JOURNAL_STASH {
    LIST_ENTRY      Link;
    LONGLONG        Offset;
    ULONG           Length;
    ULONG           Reserved;
    UCHAR           Data[1];
} EXT2_JOURNAL_STASH, *PEXT2_JOURNAL_STASH;

/* enumeration of the modified blocks */
typedef struct _EXT2_JOURNAL_CURSOR {
    PLARGE_MCB      Mcb;        /* Vcb->Extents or Journal.Pending */
    BOOLEAN         SkipSuper;  /* without the superblock */
    ULONG           Index;      /* next run in Mcb */
    ULONGLONG       Block;      /* current block */
    ULONGLONG       End;        /* end of the current run */
} EXT2_JOURNAL_CURSOR, *PEXT2_JOURNAL_CURSOR;

/* FUNCTIONS ***************************************************************/

/* Start an enumeration of the blocks that are not committed */
static VOID
Ext2JournalInitCursor(
    IN PEXT2_VCB                    Vcb,
    OUT PEXT2_JOURNAL_CURSOR        Cursor
)
{
    RtlZeroMemory(Cursor, sizeof(*Cursor));
    Cursor->Mcb = &Vcb->Extents;
    Cursor->SkipSuper = Vcb->Journal.SkipSuper;
}

static BOOLEAN
Ext2JournalNextRun(
    IN PEXT2_VCB                    Vcb,
    IN OUT PEXT2_JOURNAL_CURSOR     Cursor
)
{
    LONGLONG    Vbn, Lbn, Length;
    ULONGLONG   Start, End;

    while (FsRtlGetNextLargeMcbEntry(Cursor->Mcb, Cursor->Index,
                                     &Vbn, &Lbn, &Length)) {

        Cursor->Index++;
        if (Lbn == -1 || Vbn <= 0 || Length <= 0) {
            continue;
        }

        /* from units to blocks */
        Start = ((ULONGLONG)(Vbn - 1) << Vcb->IoUnitBits) >> BLOCK_BITS;
        End = (((ULONGLONG)(Vbn - 1 + Length) << Vcb->IoUnitBits) +
               BLOCK_SIZE - 1) >> BLOCK_BITS;

        /* two runs can be in the same block, if it's larger than a page */
        if (Start < Cursor->End) {
            Start = Cursor->End;
        }
        if (Cursor->SkipSuper &&
            Start == (SUPER_BLOCK_OFFSET >> BLOCK_BITS)) {
            Start++;
        }
        if (Start < End) {
            Cursor->Block = Start;
            Cursor->End = End;
            return TRUE;
        }
    }

    return FALSE;
}

static BOOLEAN
Ext2JournalNextBlock(
    IN PEXT2_VCB                    Vcb,
    IN OUT PEXT2_JOURNAL_CURSOR     Cursor,
    OUT PULONGLONG                  Block
)
{
    if (Cursor->Block >= Cursor->End && !Ext2JournalNextRun(Vcb, Cursor)) {
        return FALSE;
    }

    *Block = Cursor->Block++;

    return TRUE;
}

static ULONG
Ext2JournalCountBlocks(IN PEXT2_VCB Vcb)
{
    EXT2_JOURNAL_CURSOR Cursor;
    ULONGLONG           Count = 0;

    Ext2JournalInitCursor(Vcb, &Cursor);
    while (Ext2JournalNextRun(Vcb, &Cursor)) {
        Count += Cursor.End - Cursor.Block;
    }

    return (Count > 0x7FFFFFFF) ? 0x7FFFFFFF : (ULONG)Count;
}

/* Allow Seconds more, from now, when memory is missing */
static VOID
Ext2JournalSetDeadline(
    IN PEXT2_VCB    Vcb,
    IN ULONG        Seconds
)
{
    ULONGLONG       Deadline = KeQueryInterruptTime() +
                               (ULONGLONG)Seconds * 10 * 1000 * 1000;

    Vcb->Journal.Deadline = max(Vcb->Journal.Deadline, Deadline);
}

/* Returns TRUE after some time if memory was missing and it can be tried again */
static BOOLEAN
Ext2JournalRetry(
    IN PEXT2_VCB    Vcb,
    IN NTSTATUS     Status
)
{
    if (!IsMemoryMissing(Status) ||
        KeQueryInterruptTime() >= Vcb->Journal.Deadline) {
        return FALSE;
    }

    Ext2Sleep(50);

    return TRUE;
}

/* The same for a read. Any other error is tried again twice: the volume must not
   become read-only because a single read was refused. */
static BOOLEAN
Ext2JournalRetryRead(
    IN PEXT2_VCB    Vcb,
    IN NTSTATUS     Status,
    IN OUT PULONG   Tries
)
{
    if (NT_SUCCESS(Status)) {
        return FALSE;
    }
    if (IsMemoryMissing(Status)) {
        return Ext2JournalRetry(Vcb, Status);
    }
    if (Status == STATUS_VERIFY_REQUIRED ||
        IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED) || ++*Tries > 2) {
        return FALSE;
    }

    Ext2Sleep(50);

    return TRUE;
}

static NTSTATUS
Ext2JournalReadCacheOnce(
    IN PEXT2_VCB    Vcb,
    IN ULONGLONG    Block,
    IN ULONG        Number,
    OUT PVOID       Buffer
);

/* Read from the cache of the volume stream */
static NTSTATUS
Ext2JournalReadCache(
    IN PEXT2_VCB    Vcb,
    IN ULONGLONG    Block,
    IN ULONG        Number,
    OUT PVOID       Buffer
)
{
    NTSTATUS        Status;
    ULONG           Tries = 0;

    do {
        Status = Ext2JournalReadCacheOnce(Vcb, Block, Number, Buffer);
    } while (Ext2JournalRetryRead(Vcb, Status, &Tries));

    return Status;
}

static NTSTATUS
Ext2JournalReadCacheOnce(
    IN PEXT2_VCB    Vcb,
    IN ULONGLONG    Block,
    IN ULONG        Number,
    OUT PVOID       Buffer
)
{
    IO_STATUS_BLOCK IoStatus = {0};
    LARGE_INTEGER   Offset;
    NTSTATUS        Status;

    Offset.QuadPart = (LONGLONG)(Block << BLOCK_BITS);

    __try {
        if (CcCopyRead(Vcb->Volume, &Offset, Number << BLOCK_BITS,
                       TRUE, Buffer, &IoStatus)) {
            Status = IoStatus.Status;
            if (NT_SUCCESS(Status) &&
                IoStatus.Information != (Number << BLOCK_BITS)) {
                Status = STATUS_END_OF_FILE;
            }
        } else {
            Status = STATUS_CANT_WAIT;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Status = GetExceptionCode();
        if (NT_SUCCESS(Status)) {
            Status = STATUS_UNSUCCESSFUL;
        }
    }

    return Status;
}

/* Read from the disk. Buffer must be one of the buffers of the journal. */
static NTSTATUS
Ext2JournalRead(
    IN PEXT2_VCB    Vcb,
    IN ULONGLONG    Offset,
    IN ULONG        Length,
    OUT PVOID       Buffer
)
{
    NTSTATUS        Status;
    ULONG           Tries = 0;

    do {
        Status = Ext2ReadSync(Vcb, Offset, Length, Buffer, FALSE);
    } while (Ext2JournalRetryRead(Vcb, Status, &Tries));

    return Status;
}

static NTSTATUS
Ext2JournalReserveCompletion(
    IN PDEVICE_OBJECT   DeviceObject,
    IN PIRP             Irp,
    IN PVOID            Context
)
{
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);

    /* the request and its MDL are kept */
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Write, or flush, with the request that was allocated when the volume was
   mounted. Buffer must be one of the buffers of the journal. */
static NTSTATUS
Ext2JournalReserve(
    IN PEXT2_VCB    Vcb,
    IN UCHAR        Major,
    IN ULONGLONG    Offset,
    IN ULONG        Length,
    IN PVOID        Buffer
)
{
    PEXT2_JOURNAL       Journal = &Vcb->Journal;
    PDEVICE_OBJECT      Device = Vcb->TargetDeviceObject;
    PIRP                Irp = Journal->Irp;
    PIO_STACK_LOCATION  IrpSp;
    KEVENT              Event;

    /* not allocated, when the recovery of the journal is being finished */
    if (Irp == NULL || Irp->StackCount < Device->StackSize) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (Length > 0 && (!IsFlagOn(Device->Flags, DO_DIRECT_IO) ||
                       Length > Journal->BufferBlocks << BLOCK_BITS)) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    ASSERT(ExIsResourceAcquiredExclusiveLite(&Journal->Lock));

    IoReuseIrp(Irp, STATUS_NOT_SUPPORTED);
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();

    IrpSp = IoGetNextIrpStackLocation(Irp);
    IrpSp->MajorFunction = Major;

    if (Length > 0) {
        MmInitializeMdl(Journal->Mdl, Buffer, Length);
        MmBuildMdlForNonPagedPool(Journal->Mdl);
        Irp->MdlAddress = Journal->Mdl;
        Irp->UserBuffer = Buffer;
        IrpSp->Parameters.Write.Length = Length;
        IrpSp->Parameters.Write.ByteOffset.QuadPart = (LONGLONG)Offset;
    }

    IoSetCompletionRoutine(Irp, Ext2JournalReserveCompletion, &Event,
                           TRUE, TRUE, TRUE);
    IoCallDriver(Device, Irp);
    KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);

    if (Length > 0) {
        MmPrepareMdlForReuse(Journal->Mdl);
        Irp->MdlAddress = NULL;
    }

    return Irp->IoStatus.Status;
}

/* Make sure that the device wrote everything it was given */
static NTSTATUS
Ext2JournalFlush(IN PEXT2_VCB Vcb)
{
    NTSTATUS        Status;

    do {
        Status = Ext2FlushDisk(Vcb);
        if (IsMemoryMissing(Status)) {
            Status = Ext2JournalReserve(Vcb, IRP_MJ_FLUSH_BUFFERS, 0, 0, NULL);
            /* the device has no cache to flush */
            if (Status == STATUS_INVALID_DEVICE_REQUEST ||
                Status == STATUS_NOT_SUPPORTED ||
                Status == STATUS_NOT_IMPLEMENTED) {
                Status = STATUS_SUCCESS;
            }
        }
    } while (Ext2JournalRetry(Vcb, Status));

    if (!NT_SUCCESS(Status) && !IsMemoryMissing(Status)) {
        InterlockedExchange(&Vcb->Journal.WriteFailed, TRUE);
    }

    return Status;
}

/* Write metadata, or the journal */
static NTSTATUS
Ext2JournalWrite(
    IN PEXT2_VCB    Vcb,
    IN ULONGLONG    Offset,
    IN ULONG        Length,
    IN PVOID        Buffer
)
{
    NTSTATUS        Status;

    do {
        Status = Ext2WriteSync(Vcb, Offset, Length, Buffer);
        if (IsMemoryMissing(Status)) {
            Status = Ext2JournalReserve(Vcb, IRP_MJ_WRITE, Offset, Length, Buffer);
        }
    } while (Ext2JournalRetry(Vcb, Status));

    if (!NT_SUCCESS(Status) && !IsMemoryMissing(Status)) {
        InterlockedExchange(&Vcb->Journal.WriteFailed, TRUE);
    }

    return Status;
}

/* Write blocks of the journal file, that must be contiguous in the file */
static NTSTATUS
Ext2JournalWriteLog(
    IN PEXT2_VCB    Vcb,
    IN ULONG        LogBlock,
    IN ULONG        Number,
    IN PUCHAR       Buffer
)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    NTSTATUS        Status = STATUS_SUCCESS;
    ULONG           i, Skip, Count;

    for (i = 0; i < Journal->RunCount && Number > 0; i++) {

        if (LogBlock < Journal->Runs[i].LogBlock ||
            LogBlock >= Journal->Runs[i].LogBlock + Journal->Runs[i].Count) {
            continue;
        }

        Skip = LogBlock - Journal->Runs[i].LogBlock;
        Count = min(Number, Journal->Runs[i].Count - Skip);

        Status = Ext2JournalWrite(Vcb,
                                  (Journal->Runs[i].DiskBlock + Skip) << BLOCK_BITS,
                                  Count << BLOCK_BITS,
                                  Buffer);
        if (!NT_SUCCESS(Status)) {
            break;
        }

        LogBlock += Count;
        Number -= Count;
        Buffer += (SIZE_T)Count << BLOCK_BITS;
    }

    if (NT_SUCCESS(Status) && Number > 0) {
        Status = STATUS_DISK_CORRUPT_ERROR;
    }

    return Status;
}

/* Same as Ext2JournalWriteLog, but goes back to the start of the log at its
   end. Returns the next position in the log. */
static NTSTATUS
Ext2JournalWriteRing(
    IN PEXT2_VCB    Vcb,
    IN OUT PULONG   Head,
    IN ULONG        Number,
    IN PUCHAR       Buffer
)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    NTSTATUS        Status = STATUS_SUCCESS;
    ULONG           Count;

    while (Number > 0) {

        Count = min(Number, Journal->Last - *Head);
        Status = Ext2JournalWriteLog(Vcb, *Head, Count, Buffer);
        if (!NT_SUCCESS(Status)) {
            break;
        }

        Number -= Count;
        Buffer += (SIZE_T)Count << BLOCK_BITS;
        *Head += Count;
        if (*Head >= Journal->Last) {
            *Head = Journal->First;
        }
    }

    return Status;
}

/* Write the journal superblock. Start is 0 when the journal is empty. */
static NTSTATUS
Ext2JournalWriteJsb(
    IN PEXT2_VCB    Vcb,
    IN ULONG        Start,
    IN ULONG        Sequence
)
{
    PEXT2_JOURNAL           Journal = &Vcb->Journal;
    journal_superblock_t   *jsb = (journal_superblock_t *)Journal->Jsb;

    jsb->s_start = cpu_to_be32(Start);
    jsb->s_sequence = cpu_to_be32(Sequence);

    if (Journal->Csum) {
        jsb->s_checksum = 0;
        jsb->s_checksum = cpu_to_be32(ext4_chksum(&Vcb->sbi, ~0U, jsb,
                                                  sizeof(*jsb)));
    }

    return Ext2JournalWriteLog(Vcb, 0, 1, (PUCHAR)Journal->Jsb);
}

/* Read the journal superblock and check that this file can write such a
   journal. The one that is on the disk can only be read when it's empty. */
static NTSTATUS
Ext2JournalReadJsb(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL           Journal = &Vcb->Journal;
    journal_superblock_t   *jsb = (journal_superblock_t *)Journal->Jsb;
    ULONG                   Compat = 0, Incompat = 0, RoCompat = 0;
    ULONG                   Type, Checksum;
    NTSTATUS                Status;

    Status = Ext2JournalRead(Vcb, Journal->Runs[0].DiskBlock << BLOCK_BITS,
                             BLOCK_SIZE, Journal->Jsb);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    Type = be32_to_cpu(jsb->s_header.h_blocktype);
    if (jsb->s_header.h_magic != cpu_to_be32(JBD2_MAGIC_NUMBER) ||
        (Type != JBD2_SUPERBLOCK_V1 && Type != JBD2_SUPERBLOCK_V2) ||
        be32_to_cpu(jsb->s_blocksize) != BLOCK_SIZE ||
        jsb->s_errno != 0) {
        return STATUS_DISK_CORRUPT_ERROR;
    }

    if (Type == JBD2_SUPERBLOCK_V2) {
        Compat = be32_to_cpu(jsb->s_feature_compat);
        Incompat = be32_to_cpu(jsb->s_feature_incompat);
        RoCompat = be32_to_cpu(jsb->s_feature_ro_compat);
    }

    if ((Compat & ~JBD2_KNOWN_COMPAT_FEATURES) ||
        (Incompat & ~JBD2_KNOWN_INCOMPAT_FEATURES) ||
        (RoCompat & ~JBD2_KNOWN_ROCOMPAT_FEATURES)) {
        return STATUS_NOT_SUPPORTED;
    }

    Journal->Csum = 0;
    if (Incompat & JBD2_FEATURE_INCOMPAT_CSUM_V3) {
        Journal->Csum = 3;
    } else if (Incompat & JBD2_FEATURE_INCOMPAT_CSUM_V2) {
        Journal->Csum = 2;
    }
    Journal->Is64Bit = IsFlagOn(Incompat, JBD2_FEATURE_INCOMPAT_64BIT);

    if (Journal->Csum) {
        if (jsb->s_checksum_type != JBD2_CRC32C_CHKSUM) {
            return STATUS_NOT_SUPPORTED;
        }
        Checksum = be32_to_cpu(jsb->s_checksum);
        jsb->s_checksum = 0;
        if (Checksum != ext4_chksum(&Vcb->sbi, ~0U, jsb, sizeof(*jsb))) {
            return STATUS_DISK_CORRUPT_ERROR;
        }
        jsb->s_checksum = cpu_to_be32(Checksum);
        Journal->CsumSeed = ext4_chksum(&Vcb->sbi, ~0U, jsb->s_uuid,
                                        sizeof(jsb->s_uuid));
    }

    /* same sizes as journal_tag_bytes() */
    if (Journal->Csum == 3) {
        Journal->TagSize = sizeof(journal_block_tag3_t);
    } else {
        Journal->TagSize = sizeof(journal_block_tag_t);
        if (Journal->Csum == 2) {
            Journal->TagSize += sizeof(__u16);
        }
        if (!Journal->Is64Bit) {
            Journal->TagSize -= sizeof(__u32);
        }
    }

    Journal->First = be32_to_cpu(jsb->s_first);
    Journal->Last = be32_to_cpu(jsb->s_maxlen);
    if (Journal->First == 0 || Journal->Last > Journal->LogBlocks ||
        Journal->First + 64 > Journal->Last) {
        return STATUS_DISK_CORRUPT_ERROR;
    }

    /* the caller must have recovered the journal before */
    if (jsb->s_start != 0) {
        return STATUS_DISK_CORRUPT_ERROR;
    }
    Journal->Sequence = be32_to_cpu(jsb->s_sequence);

    /* the first tag of a descriptor block is followed by an uuid */
    Journal->TagsPerBlock = (BLOCK_SIZE - sizeof(journal_header_t) - 16 -
                             (Journal->Csum ?
                              sizeof(struct jbd2_journal_block_tail) : 0)) /
                            Journal->TagSize;
    Journal->TagsPerBlock = min(Journal->TagsPerBlock,
                                Journal->BufferBlocks - 1);

    return STATUS_SUCCESS;
}

/* Modify some fields of the superblock that is on the disk, or replace it with
   the one of the Vcb, without waiting for a transaction. */
static NTSTATUS
Ext2JournalWriteSuper(
    IN PEXT2_VCB    Vcb,
    IN BOOLEAN      bReplace,
    IN BOOLEAN      bRecover,
    IN BOOLEAN      bClean
)
{
    PEXT2_JOURNAL            Journal = &Vcb->Journal;
    struct ext4_super_block *es;
    ULONG                    Start, Length;
    NTSTATUS                 Status;

    /* a sector can be larger than the superblock */
    Start = SUPER_BLOCK_OFFSET - SUPER_BLOCK_OFFSET % SECTOR_SIZE;
    Length = CEILING_ALIGNED(ULONG, SUPER_BLOCK_OFFSET +
                             (ULONG)sizeof(EXT2_SUPER_BLOCK) - Start, SECTOR_SIZE);

    Status = Ext2JournalRead(Vcb, Start, Length, Journal->Buffer);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    es = (struct ext4_super_block *)(Journal->Buffer +
                                     SUPER_BLOCK_OFFSET - Start);
    if (es->s_magic != cpu_to_le16(EXT2_SUPER_MAGIC)) {
        return STATUS_WRONG_VOLUME;
    }

    if (bReplace) {
        RtlCopyMemory(es, Vcb->SuperBlock, sizeof(EXT2_SUPER_BLOCK));
    } else {
        if (bRecover) {
            es->s_feature_incompat |=
                cpu_to_le32(EXT4_FEATURE_INCOMPAT_RECOVER);
        }
        if (!bClean) {
            es->s_state &= cpu_to_le16(~EXT4_VALID_FS);
        }
    }

    if (ext4_has_metadata_csum(&Vcb->sb)) {
        es->s_checksum = cpu_to_le32(ext4_chksum(&Vcb->sbi, ~0U, es,
                                     FIELD_OFFSET(struct ext4_super_block,
                                                  s_checksum)));
    }

    Status = Ext2JournalWrite(Vcb, Start, Length, Journal->Buffer);
    if (NT_SUCCESS(Status)) {
        RtlCopyMemory(Journal->Super, es, sizeof(*es));
    }

    return Status;
}

/* Is the superblock the same as on the disk, except for what Linux does not
   expect to be exact after a crash ? */
static BOOLEAN
Ext2JournalIsSuperWritten(IN PEXT2_VCB Vcb)
{
    struct ext4_super_block *Disk = Vcb->Journal.Super;
    struct ext4_super_block *es = (struct ext4_super_block *)Vcb->SuperBlock;

    Disk->s_free_blocks_count_lo = es->s_free_blocks_count_lo;
    Disk->s_free_blocks_count_hi = es->s_free_blocks_count_hi;
    Disk->s_free_inodes_count = es->s_free_inodes_count;
    Disk->s_checksum = es->s_checksum;

    return RtlEqualMemory(Disk, es, sizeof(*es));
}

/* Write the metadata that a cursor enumerates to its final place */
static NTSTATUS
Ext2JournalWriteHome(
    IN PEXT2_VCB                    Vcb,
    IN OUT PEXT2_JOURNAL_CURSOR     Cursor,
    IN PVOID                        Buffer,
    IN ULONG                        BufferBlocks
)
{
    ULONG               Count;
    NTSTATUS            Status = STATUS_SUCCESS;

    while (NT_SUCCESS(Status) && Ext2JournalNextRun(Vcb, Cursor)) {

        while (Cursor->Block < Cursor->End) {

            Count = (ULONG)min(Cursor->End - Cursor->Block, BufferBlocks);
            Status = Ext2JournalReadCache(Vcb, Cursor->Block, Count, Buffer);
            if (NT_SUCCESS(Status)) {
                Status = Ext2JournalWrite(Vcb, Cursor->Block << BLOCK_BITS,
                                          Count << BLOCK_BITS, Buffer);
            }
            if (!NT_SUCCESS(Status)) {
                break;
            }
            Cursor->Block += Count;
        }
    }

    return Status;
}

/* Same for what is only in the log. If that fails, the log still has it. */
static NTSTATUS
Ext2JournalWritePending(
    IN PEXT2_VCB    Vcb,
    IN BOOLEAN      bSkipSuper
)
{
    PEXT2_JOURNAL       Journal = &Vcb->Journal;
    EXT2_JOURNAL_CURSOR Cursor;

    Ext2JournalInitCursor(Vcb, &Cursor);
    Cursor.Mcb = &Journal->Pending;
    Cursor.SkipSuper = bSkipSuper;

    return Ext2JournalWriteHome(Vcb, &Cursor, Journal->Buffer,
                                Journal->BufferBlocks);
}

/* Add what was just committed to Journal.Pending. Returns FALSE if there is not
   enough memory, a part of it can be missing then. */
static BOOLEAN
Ext2JournalAddPending(IN PEXT2_VCB Vcb)
{
    LONGLONG    Vbn, Lbn, Length;
    ULONG       Index;
    BOOLEAN     rc = TRUE;

    __try {
        for (Index = 0;
             rc && FsRtlGetNextLargeMcbEntry(&Vcb->Extents, Index,
                                             &Vbn, &Lbn, &Length);
             Index++) {
            if (Lbn != -1 && Vbn > 0 && Length > 0) {
                rc = FsRtlAddLargeMcbEntry(&Vcb->Journal.Pending,
                                           Vbn, Lbn, Length);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        rc = FALSE;
    }

    return rc;
}

static VOID
Ext2JournalDropStash(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL       Journal = &Vcb->Journal;
    PEXT2_JOURNAL_STASH Stash;
    ULONG               i;

    if (Journal->StashCount == 0) {
        return;
    }

    for (i = 0; i < EXT2_JOURNAL_HASH; i++) {
        while (!IsListEmpty(&Journal->Stash[i])) {
            Stash = CONTAINING_RECORD(RemoveHeadList(&Journal->Stash[i]),
                                      EXT2_JOURNAL_STASH, Link);
            Ext2FreePool(Stash, EXT2_JOURNAL_STASH_MAGIC);
        }
    }

    Journal->StashCount = 0;
}

/* The disk is now the same as the cache */
static VOID
Ext2JournalSetWritten(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;

    ExAcquireResourceExclusiveLite(&Journal->StashLock, TRUE);
    Ext2ClearAllExtents(&Vcb->Extents);
    Ext2ClearAllExtents(&Journal->Pending);
    Ext2JournalDropStash(Vcb);
    ExReleaseResourceLite(&Journal->StashLock);

    Journal->PendingBlocks = 0;
    Journal->PendingSuper = FALSE;

    if (Journal->FreedBlocks) {
        Ext2ClearAllExtents(&Journal->Freed);
        Journal->FreedBlocks = 0;
        Journal->FreedUnknown = FALSE;
    }

    InterlockedExchange(&Journal->DirtyUnits, 0);
    InterlockedExchange(&Vcb->MetadataDirty, 0);
}

/* The log is now the same as the cache. Returns FALSE if something has to be
   written to its final place at once, because it's not in the cache. */
static BOOLEAN
Ext2JournalSetCommitted(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    BOOLEAN         rc = FALSE;

    ExAcquireResourceExclusiveLite(&Journal->StashLock, TRUE);
    if (Journal->StashCount == 0) {
        Ext2ClearAllExtents(&Vcb->Extents);
        rc = TRUE;
    }
    ExReleaseResourceLite(&Journal->StashLock);

    if (rc) {
        InterlockedExchange(&Journal->DirtyUnits, 0);
        InterlockedExchange(&Vcb->MetadataDirty, 0);
    }

    return rc;
}

/* The journal can't be trusted any more. Its last transactions are complete or
   do not exist, so leave it to the next mount and stop writing. */
static VOID
Ext2JournalAbort(
    IN PEXT2_VCB    Vcb,
    IN NTSTATUS     Status
)
{
    DbgPrint("Ext2Fsd: journal aborted (%xh), volume is now read-only.\n",
             Status);
    Vcb->Journal.State = EXT2_JOURNAL_ABORTED;
    SetLongFlag(Vcb->Flags, VCB_READ_ONLY);
}

/* Put the superblock in the cache. A commit must not be left by an exception: the
   thread that commits regularly has no handler for it. */
static VOID
Ext2JournalSaveSuper(IN PEXT2_VCB Vcb)
{
    BOOLEAN     rc;

    __try {
        rc = Ext2SaveSuper(NULL, Vcb);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        rc = FALSE;
    }

    /* the next commit is refused */
    if (!rc) {
        Ext2ChangeLost(Vcb);
    }
}

/* From an empty journal to one that must be recovered after a crash */
static NTSTATUS
Ext2JournalActivate(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    NTSTATUS        Status;

    /* another program could have used it while the volume was locked */
    Status = Ext2JournalReadJsb(Vcb);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    Status = Ext2JournalWriteSuper(Vcb, FALSE, TRUE, TRUE);
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalFlush(Vcb);
    }
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    SetLongFlag(Vcb->SuperBlock->s_feature_incompat,
                EXT3_FEATURE_INCOMPAT_RECOVER);
    Ext2JournalSaveSuper(Vcb);

    Journal->Head = Journal->First;
    Journal->TailBlocks = 0;
    Journal->State = EXT2_JOURNAL_ACTIVE;

    return STATUS_SUCCESS;
}

/* Write the transaction to the log, without its commit block */
static NTSTATUS
Ext2JournalWriteBody(
    IN PEXT2_VCB    Vcb,
    IN ULONG        Number,
    IN OUT PULONG   Head
)
{
    PEXT2_JOURNAL       Journal = &Vcb->Journal;
    EXT2_JOURNAL_CURSOR Cursor;
    journal_header_t   *Header = (journal_header_t *)Journal->Buffer;
    ULONGLONG           Block;
    PUCHAR              Data, Tag;
    ULONG               i, Count, Flags, Checksum;
    __be32              Sequence = cpu_to_be32(Journal->Sequence);
    NTSTATUS            Status = STATUS_SUCCESS;

    Ext2JournalInitCursor(Vcb, &Cursor);

    while (Number > 0) {

        Count = min(Number, Journal->TagsPerBlock);

        RtlZeroMemory(Journal->Buffer, BLOCK_SIZE);
        Header->h_magic = cpu_to_be32(JBD2_MAGIC_NUMBER);
        Header->h_blocktype = cpu_to_be32(JBD2_DESCRIPTOR_BLOCK);
        Header->h_sequence = Sequence;
        Tag = Journal->Buffer + sizeof(journal_header_t);

        for (i = 0; i < Count; i++) {

            if (!Ext2JournalNextBlock(Vcb, &Cursor, &Block)) {
                return STATUS_INTERNAL_ERROR;
            }

            Data = Journal->Buffer + ((SIZE_T)(i + 1) << BLOCK_BITS);
            Status = Ext2JournalReadCache(Vcb, Block, 1, Data);
            if (!NT_SUCCESS(Status)) {
                return Status;
            }

            Flags = 0;
            if (i > 0) {
                Flags |= JBD2_FLAG_SAME_UUID;
            }
            if (i + 1 == Count) {
                Flags |= JBD2_FLAG_LAST_TAG;
            }

            /* a data block must not look like a block of the journal */
            if (*(__be32 *)Data == cpu_to_be32(JBD2_MAGIC_NUMBER)) {
                *(__be32 *)Data = 0;
                Flags |= JBD2_FLAG_ESCAPE;
            }

            Checksum = 0;
            if (Journal->Csum) {
                Checksum = ext4_chksum(&Vcb->sbi, Journal->CsumSeed,
                                       &Sequence, sizeof(Sequence));
                Checksum = ext4_chksum(&Vcb->sbi, Checksum, Data, BLOCK_SIZE);
            }

            if (Journal->Csum == 3) {
                journal_block_tag3_t *Tag3 = (journal_block_tag3_t *)Tag;
                Tag3->t_blocknr = cpu_to_be32((ULONG)Block);
                Tag3->t_flags = cpu_to_be32(Flags);
                Tag3->t_blocknr_high = cpu_to_be32((ULONG)(Block >> 32));
                Tag3->t_checksum = cpu_to_be32(Checksum);
            } else {
                journal_block_tag_t *Tag2 = (journal_block_tag_t *)Tag;
                Tag2->t_blocknr = cpu_to_be32((ULONG)Block);
                Tag2->t_checksum = cpu_to_be16((USHORT)Checksum);
                Tag2->t_flags = cpu_to_be16((USHORT)Flags);
                if (Journal->Is64Bit) {
                    Tag2->t_blocknr_high = cpu_to_be32((ULONG)(Block >> 32));
                }
            }

            Tag += Journal->TagSize;
            if (i == 0) {
                RtlCopyMemory(Tag, ((journal_superblock_t *)
                                    Journal->Jsb)->s_uuid, 16);
                Tag += 16;
            }
        }

        if (Journal->Csum) {
            struct jbd2_journal_block_tail *Tail;
            Tail = (struct jbd2_journal_block_tail *)
                   (Journal->Buffer + BLOCK_SIZE - sizeof(*Tail));
            Checksum = ext4_chksum(&Vcb->sbi, Journal->CsumSeed,
                                   Journal->Buffer, BLOCK_SIZE);
            Tail->t_checksum = cpu_to_be32(Checksum);
        }

        Status = Ext2JournalWriteRing(Vcb, Head, Count + 1, Journal->Buffer);
        if (!NT_SUCCESS(Status)) {
            return Status;
        }

        Number -= Count;
    }

    return Status;
}

static NTSTATUS
Ext2JournalWriteCommitBlock(
    IN PEXT2_VCB    Vcb,
    IN OUT PULONG   Head
)
{
    PEXT2_JOURNAL           Journal = &Vcb->Journal;
    struct commit_header   *Commit = (struct commit_header *)Journal->Buffer;
    LARGE_INTEGER           SysTime;
    ULONG                   Seconds, SecondsHigh;

    KeQuerySystemTime(&SysTime);
    Ext2TimeToSecondsSince1970(&SysTime, &Seconds, &SecondsHigh);

    RtlZeroMemory(Journal->Buffer, BLOCK_SIZE);
    Commit->h_magic = cpu_to_be32(JBD2_MAGIC_NUMBER);
    Commit->h_blocktype = cpu_to_be32(JBD2_COMMIT_BLOCK);
    Commit->h_sequence = cpu_to_be32(Journal->Sequence);
    Commit->h_commit_sec = cpu_to_be64((ULONGLONG)Seconds);
    if (Journal->Csum) {
        Commit->h_chksum[0] = cpu_to_be32(ext4_chksum(&Vcb->sbi,
                                                      Journal->CsumSeed,
                                                      Journal->Buffer,
                                                      BLOCK_SIZE));
    }

    return Ext2JournalWriteRing(Vcb, Head, 1, Journal->Buffer);
}

/* The transaction is larger than the journal, or than what the previous ones left
   of it, which should not happen as they can only take a quarter of it. Write it
   without the journal, but tell e2fsck to check everything if this is
   interrupted. Started is set when the metadata could be half written. */
static NTSTATUS
Ext2JournalWriteOversized(
    IN PEXT2_VCB    Vcb,
    OUT PBOOLEAN    Started
)
{
    PEXT2_JOURNAL       Journal = &Vcb->Journal;
    EXT2_JOURNAL_CURSOR Cursor;
    __le16              State = Vcb->SuperBlock->s_state;
    NTSTATUS            Status;

    /* the last transactions in the log are still valid after this */
    Status = Ext2JournalWriteSuper(Vcb, FALSE, TRUE, FALSE);
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalFlush(Vcb);
    }
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    /* but they must not be replayed over what follows */
    Ext2JournalSetDeadline(Vcb, EXT2_JOURNAL_RETRY_LAST);
    Status = Ext2JournalWriteJsb(Vcb, 0, Journal->Sequence);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    *Started = TRUE;
    Status = Ext2JournalFlush(Vcb);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    Journal->TailBlocks = 0;
    Vcb->SuperBlock->s_state &= cpu_to_le16(~EXT4_VALID_FS);
    Ext2JournalSaveSuper(Vcb);

    /* don't stop in the middle */
    Ext2JournalSetDeadline(Vcb, EXT2_JOURNAL_RETRY_LAST);

    Ext2JournalInitCursor(Vcb, &Cursor);
    Status = Ext2JournalWriteHome(Vcb, &Cursor, Journal->Buffer,
                                  Journal->BufferBlocks);
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalWritePending(Vcb, TRUE);
    }
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalFlush(Vcb);
    }

    Vcb->SuperBlock->s_state = State;
    Ext2JournalSaveSuper(Vcb);

    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalWriteSuper(Vcb, TRUE, FALSE, FALSE);
    }
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalFlush(Vcb);
    }
    if (NT_SUCCESS(Status)) {
        Ext2TrimFreed(Vcb);
        Ext2JournalSetWritten(Vcb);
    }

    return Status;
}

/* Wait until the data that new metadata refers to is written */
BOOLEAN
Ext2JournalWaitForData(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    LARGE_INTEGER   Timeout;
    ULONG           i;

    Timeout.QuadPart = (LONGLONG)-10 * 1000 * 1000; /* 1 second */

    for (i = 0; i < 30; i++) {
        KeClearEvent(&Journal->DataWritten);
        if (Journal->DataWrites == 0) {
            return TRUE;
        }
        KeWaitForSingleObject(&Journal->DataWritten, Executive, KernelMode,
                              FALSE, &Timeout);
    }

    return (Journal->DataWrites == 0);
}

/* Commit everything that was modified. If bLogOnly is set, it can be written to
   its final place by a later commit. Journal.Lock must be held exclusive. */
static NTSTATUS
Ext2JournalCommitAll(
    IN PEXT2_VCB    Vcb,
    IN BOOLEAN      bLogOnly
)
{
    PEXT2_JOURNAL       Journal = &Vcb->Journal;
    EXT2_JOURNAL_CURSOR Cursor;
    ULONG               Number, Needed, Size, Head;
    BOOLEAN             bAdded = TRUE;
    NTSTATUS            Status;

    ASSERT(ExIsResourceAcquiredExclusiveLite(&Journal->Lock));

    if (Journal->State == EXT2_JOURNAL_ABORTED) {
        return STATUS_MEDIA_WRITE_PROTECTED;
    }

    /* The disk refused something, for example when a program flushed a file. The
       data that the metadata refers to could be lost. */
    if (Journal->WriteFailed) {
        Ext2JournalAbort(Vcb, STATUS_IO_DEVICE_ERROR);
        return STATUS_MEDIA_WRITE_PROTECTED;
    }

    if (Ext2JournalCountBlocks(Vcb) == 0 && Journal->PendingBlocks == 0) {
        Ext2JournalSetWritten(Vcb);
        return STATUS_SUCCESS;
    }

    /* the volume could now belong to another Vcb */
    if (!IsMounted(Vcb) || IsFlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING)) {
        return STATUS_VOLUME_DISMOUNTED;
    }
    if (IsFlagOn(Vcb->Flags, VCB_DEVICE_REMOVED)) {
        return STATUS_NO_SUCH_DEVICE;
    }

    if (!Ext2JournalWaitForData(Vcb)) {
        return STATUS_IO_TIMEOUT;
    }

    /* nothing may be written to another media */
    if (Ext2IsNewMedia(Vcb, FALSE)) {
        return STATUS_VERIFY_REQUIRED;
    }

    if (Journal->State == EXT2_JOURNAL_CLEAN) {
        Status = Ext2JournalActivate(Vcb);
        if (!NT_SUCCESS(Status)) {
            if (Journal->WriteFailed) {
                Ext2JournalAbort(Vcb, Status);
            }
            return Status;
        }
    }

    Journal->SkipSuper = Ext2JournalIsSuperWritten(Vcb);
    Number = Ext2JournalCountBlocks(Vcb);
    if (Number == 0) {
        /* Ext2JournalDeactivate will write the superblock */
        if (Journal->PendingBlocks == 0) {
            Ext2JournalSetWritten(Vcb);
            return STATUS_SUCCESS;
        }
        goto writehome;
    }
    Needed = Number + (Number + Journal->TagsPerBlock - 1) /
             Journal->TagsPerBlock + 1;
    Size = Journal->Last - Journal->First;

    if (Journal->PendingBlocks + Needed + 1 > Size) {
        BOOLEAN Started = FALSE;

        /* it can be tried again if the log still has its transactions */
        Status = Ext2JournalWriteOversized(Vcb, &Started);
        if (!NT_SUCCESS(Status) && (Started || Journal->WriteFailed)) {
            Ext2JournalAbort(Vcb, Status);
        }
        return Status;
    }

    Head = Journal->Head;
    Status = STATUS_SUCCESS;

    /* The new start of the log reaches the disk with the transaction. But the
       superblock must not refer to the last transactions while they are being
       overwritten. If they are still needed, this one is added after them. */
    if (Journal->PendingBlocks == 0) {
        Status = Ext2JournalWriteJsb(Vcb, Head, Journal->Sequence);
        if (NT_SUCCESS(Status) && Needed + Journal->TailBlocks >= Size) {
            Status = Ext2JournalFlush(Vcb);
        }
    }
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalWriteBody(Vcb, Number, &Head);
    }
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalFlush(Vcb);
    }
    if (!NT_SUCCESS(Status)) {
        /* Nothing was committed. It can be tried again if memory was missing or
           if the cache could not be read, but not if the disk refused a write or
           a flush: it could have lost the data of the files too, and the next
           flush would succeed. */
        DEBUG(DL_ERR, ("Ext2JournalCommit: can't write the log: %xh\n", Status));
        if (Journal->WriteFailed) {
            Ext2JournalAbort(Vcb, Status);
        }
        return Status;
    }

    /* don't stop in the middle */
    Ext2JournalSetDeadline(Vcb, EXT2_JOURNAL_RETRY_LAST);

    Status = Ext2JournalWriteCommitBlock(Vcb, &Head);
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalFlush(Vcb);
    }
    if (!NT_SUCCESS(Status)) {
        Ext2JournalAbort(Vcb, Status);
        return Status;
    }

    RtlCopyMemory(Journal->Super, Vcb->SuperBlock, sizeof(*Journal->Super));
    Journal->Head = Head;
    Journal->Sequence++;
    Journal->PendingBlocks += Needed;
    if (!Journal->SkipSuper) {
        Journal->PendingSuper = TRUE;
    }

    /* keep enough space in the log for the next transactions */
    bAdded = Ext2JournalAddPending(Vcb);
    if (bLogOnly && bAdded && Journal->PendingBlocks <= Size / 4 &&
        Ext2JournalSetCommitted(Vcb)) {
        return STATUS_SUCCESS;
    }

writehome:

    /* don't stop in the middle */
    Ext2JournalSetDeadline(Vcb, EXT2_JOURNAL_RETRY_LAST);

    Status = Ext2JournalWritePending(Vcb, !Journal->PendingSuper);
    if (NT_SUCCESS(Status) && !bAdded) {
        Ext2JournalInitCursor(Vcb, &Cursor);
        Status = Ext2JournalWriteHome(Vcb, &Cursor, Journal->Buffer,
                                      Journal->BufferBlocks);
    }
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalFlush(Vcb);
    }
    if (!NT_SUCCESS(Status)) {
        /* if only memory was missing, the log still has everything and a later
           commit does this again */
        if (Journal->WriteFailed || !IsMemoryMissing(Status) || !bAdded ||
            !Ext2JournalSetCommitted(Vcb)) {
            Ext2JournalAbort(Vcb, Status);
        }
        return Status;
    }

    Journal->TailBlocks = Journal->PendingBlocks;

    /* a crash can't bring back the freed blocks any more */
    Ext2TrimFreed(Vcb);
    Ext2JournalSetWritten(Vcb);

    return STATUS_SUCCESS;
}

static NTSTATUS
Ext2JournalCommit(
    IN PEXT2_VCB    Vcb,
    IN BOOLEAN      bLogOnly,
    IN ULONG        Seconds
)
{
    NTSTATUS        Status;

    Vcb->Journal.Deadline = 0;
    Ext2JournalSetDeadline(Vcb, Seconds);

    Status = Ext2JournalCommitAll(Vcb, bLogOnly);

    Vcb->Journal.SkipSuper = FALSE;

    return Status;
}

/* Mark the journal as empty: there is nothing to recover if the device is
   removed. Everything must be committed. */
static NTSTATUS
Ext2JournalDeactivate(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    NTSTATUS        Status;

    if (Journal->State != EXT2_JOURNAL_ACTIVE) {
        return STATUS_SUCCESS;
    }

    if (!IsMounted(Vcb) || FlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING |
                                              VCB_DEVICE_REMOVED)) {
        return STATUS_VOLUME_DISMOUNTED;
    }

    /* nothing may be written to another media */
    if (Ext2IsNewMedia(Vcb, FALSE)) {
        return STATUS_VERIFY_REQUIRED;
    }

    Status = Ext2JournalWriteJsb(Vcb, 0, Journal->Sequence);
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalFlush(Vcb);
    }
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    /* nothing else is modified, so the superblock needs no transaction */
    ClearLongFlag(Vcb->SuperBlock->s_feature_incompat,
                  EXT3_FEATURE_INCOMPAT_RECOVER);
    Ext2JournalSaveSuper(Vcb);

    Status = Ext2JournalWriteSuper(Vcb, TRUE, FALSE, FALSE);
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalFlush(Vcb);
    }
    if (!NT_SUCCESS(Status)) {
        SetLongFlag(Vcb->SuperBlock->s_feature_incompat,
                    EXT3_FEATURE_INCOMPAT_RECOVER);
        Ext2JournalSaveSuper(Vcb);
        return Status;
    }

    Ext2JournalSetWritten(Vcb);
    Journal->State = EXT2_JOURNAL_CLEAN;

    return STATUS_SUCCESS;
}

/* Commit, and empty the journal if bClean is set. If memory is missing, nothing is
   lost, but the volume must not be dismounted: see IsMemoryMissing. The caller must not hold
   Vcb->MainResource or a Fcb lock. */
NTSTATUS
Ext2JournalSync(
    IN PEXT2_VCB    Vcb,
    IN BOOLEAN      bClean
)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    NTSTATUS        Status;

    if (!IsVcbJournaling(Vcb)) {
        return STATUS_SUCCESS;
    }

    /* can't commit the half of an operation */
    if (ExIsResourceAcquiredSharedLite(&Journal->Lock)) {
        return STATUS_SUCCESS;
    }

    ExAcquireResourceExclusiveLite(&Journal->Lock, TRUE);
    __try {
        Status = Ext2JournalCommit(Vcb, FALSE, bClean ? EXT2_JOURNAL_RETRY_LAST :
                                                        EXT2_JOURNAL_RETRY);
        if (NT_SUCCESS(Status) && bClean) {
            Status = Ext2JournalDeactivate(Vcb);
        }
    } __finally {
        ExReleaseResourceLite(&Journal->Lock);
    }

    /* a locked volume is not cleaned regularly */
    if (bClean && Journal->CacheDirty && IsMounted(Vcb)) {
        ExAcquireResourceExclusiveLite(&Vcb->MainResource, TRUE);
        Ext2FlushVcb(Vcb);
        ExReleaseResourceLite(&Vcb->MainResource);
    }

    return Status;
}

/* The device could be unplugged: commit, but write only to the log. The regular
   commit does the rest. Same locks as Ext2JournalSync. */
NTSTATUS
Ext2JournalSyncLog(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    NTSTATUS        Status;

    if (!IsVcbJournaling(Vcb) ||
        ExIsResourceAcquiredSharedLite(&Journal->Lock)) {
        return STATUS_SUCCESS;
    }

    ExAcquireResourceExclusiveLite(&Journal->Lock, TRUE);
    __try {
        /* another thread could have done it while this one was waiting */
        Status = STATUS_SUCCESS;
        if (Vcb->MetadataDirty) {
            Status = Ext2JournalCommit(Vcb, TRUE, EXT2_JOURNAL_RETRY);
        }
    } __finally {
        ExReleaseResourceLite(&Journal->Lock);
    }

    return Status;
}

/* Same as Ext2JournalSync for callers that hold other locks: does nothing if
   the metadata is being modified, so they must call Ext2JournalSync later. */
NTSTATUS
Ext2JournalTryCommit(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    NTSTATUS        Status;

    if (ExIsResourceAcquiredSharedLite(&Journal->Lock) ||
        !ExAcquireResourceExclusiveLite(&Journal->Lock, FALSE)) {
        return STATUS_SUCCESS;
    }

    __try {
        Status = Ext2JournalCommit(Vcb, FALSE, EXT2_JOURNAL_RETRY);
    } __finally {
        ExReleaseResourceLite(&Journal->Lock);
    }

    return Status;
}

/* Clean the cache of the volume, without waiting. Returns FALSE if it's busy. */
static BOOLEAN
Ext2JournalCleanCache(IN PEXT2_VCB Vcb)
{
    if (Vcb->Journal.CacheDirty) {
        if (!ExAcquireResourceExclusiveLite(&Vcb->MainResource, FALSE)) {
            return FALSE;
        }
        Ext2FlushVcb(Vcb);
        ExReleaseResourceLite(&Vcb->MainResource);
    }

    return TRUE;
}

/* Called regularly for every volume. Returns FALSE if the volume is busy. */
BOOLEAN
Ext2JournalPeriodicCommit(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    NTSTATUS        Status;
    BOOLEAN         bDirty = (Vcb->MetadataDirty != 0);

    if (!IsMounted(Vcb) ||
        FlagOn(Vcb->Flags, VCB_DISMOUNT_PENDING | VCB_VOLUME_LOCKED |
                           VCB_DEVICE_REMOVED)) {
        return TRUE;
    }
    if (Journal->State == EXT2_JOURNAL_ABORTED ||
        (!bDirty && Journal->State == EXT2_JOURNAL_CLEAN)) {
        return Ext2JournalCleanCache(Vcb);
    }

    /* don't wait at first, because the caller holds the global lock */
    if (!ExAcquireResourceExclusiveLite(&Journal->Lock, FALSE)) {
        if (!bDirty || ++Journal->BusyCount < 20) {
            return !bDirty;
        }
        ExAcquireResourceExclusiveLite(&Journal->Lock, TRUE);
    }
    Journal->BusyCount = 0;

    __try {
        Status = Ext2JournalCommit(Vcb, FALSE, EXT2_JOURNAL_RETRY);
        if (NT_SUCCESS(Status) && !bDirty) {
            /* nothing was modified since the last time */
            Status = Ext2JournalDeactivate(Vcb);
        }
        if (!NT_SUCCESS(Status)) {
            DEBUG(DL_ERR, ("Ext2JournalPeriodicCommit: failed: %xh\n", Status));
        }
    } __finally {
        ExReleaseResourceLite(&Journal->Lock);
    }

    return Ext2JournalCleanCache(Vcb);
}

/* Is a commit needed before modifying Blocks more blocks ? */
static BOOLEAN
Ext2JournalIsFull(
    IN PEXT2_VCB    Vcb,
    IN ULONGLONG    Blocks
)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    ULONGLONG       Limit, Free;

    if (Journal->FreedUnknown) {
        return TRUE;
    }

    if (Journal->FreedBlocks) {
        Free = ext3_free_blocks_count(SUPER_BLOCK);
        if (Free < Journal->FreedBlocks + (ULONG)Vcb->Promised + Blocks +
                   EXT2_JOURNAL_MIN_FREE) {
            return TRUE;
        }
    }

    Limit = min((ULONGLONG)(Journal->Last - Journal->First) << BLOCK_BITS >> 2,
                EXT2_JOURNAL_MAX_DIRTY);
    if (((ULONGLONG)(ULONG)Journal->DirtyUnits << Vcb->IoUnitBits) < Limit) {
        return FALSE;
    }

    /* the same blocks could have been counted many times */
    Blocks = Ext2JournalCountBlocks(Vcb);
    if ((Blocks << BLOCK_BITS) < Limit) {
        InterlockedExchange(&Journal->DirtyUnits,
                            (LONG)(Blocks << BLOCK_BITS >> Vcb->IoUnitBits));
        return FALSE;
    }

    return TRUE;
}

/* Must be called before modifying the metadata. bNested must be set if locks
   could be held by the caller. */
VOID
Ext2JournalBegin(
    IN PEXT2_VCB    Vcb,
    IN ULONGLONG    Length,
    IN BOOLEAN      bNested
)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;

    if (bNested || ExIsResourceAcquiredSharedLite(&Journal->Lock)) {
        ExAcquireSharedStarveExclusive(&Journal->Lock, TRUE);
        return;
    }

    if (IsVcbJournaling(Vcb) && Journal->State != EXT2_JOURNAL_ABORTED &&
        Ext2JournalIsFull(Vcb, Length >> BLOCK_BITS)) {
        Ext2JournalSync(Vcb, FALSE);
    }

    ExAcquireResourceSharedLite(&Journal->Lock, TRUE);
}

VOID
Ext2JournalEnd(IN PEXT2_VCB Vcb)
{
    ExReleaseResourceLite(&Vcb->Journal.Lock);
}

/* Does this IRP_MJ_CREATE open the volume itself ? */
BOOLEAN
Ext2IsVolumeOpen(IN PFILE_OBJECT FileObject)
{
    PEXT2_FCBVCB    Xcb = (PEXT2_FCBVCB)FileObject->FsContext;

    /* it can also be opened again from one of it's handles */
    if (Xcb == NULL && FileObject->RelatedFileObject != NULL &&
        FileObject->FileName.Length == 0) {
        Xcb = (PEXT2_FCBVCB)FileObject->RelatedFileObject->FsContext;
    }

    return ((FileObject->FileName.Length == 0 &&
             FileObject->RelatedFileObject == NULL) ||
            (Xcb && Xcb->Identifier.Type == EXT2VCB));
}

/* Ext2JournalBegin for the requests that modify the metadata from the start to
   the end. Returns the Vcb to be given to Ext2JournalEndRequest, or NULL. */
PEXT2_VCB
Ext2JournalBeginRequest(IN PEXT2_IRP_CONTEXT IrpContext)
{
    PEXT2_VCB           Vcb;
    PFILE_OBJECT        FileObject = IrpContext->FileObject;
    PEXT2_FCB           Fcb;
    PIO_STACK_LOCATION  IrpSp;
    ULONGLONG           Length = 0;
    BOOLEAN             bNested = !IrpContext->IsTopLevel;

    if (IrpContext->Irp == NULL || FileObject == NULL ||
        IsExt2FsDevice(IrpContext->DeviceObject) ||
        KeGetCurrentIrql() > APC_LEVEL) {
        return NULL;
    }

    Vcb = (PEXT2_VCB)IrpContext->DeviceObject->DeviceExtension;
    if (Vcb == NULL || Vcb->Identifier.Type != EXT2VCB ||
        Vcb->Identifier.Size != sizeof(EXT2_VCB) ||
        !IsVcbInited(Vcb) || !IsVcbUsingJournalLock(Vcb)) {
        return NULL;
    }

    IrpSp = IoGetCurrentIrpStackLocation(IrpContext->Irp);
    Fcb = (PEXT2_FCB)FileObject->FsContext;

    switch (IrpContext->MajorFunction) {

    case IRP_MJ_CREATE:

        /* opening the volume could commit */
        if (Ext2IsVolumeOpen(IrpSp->FileObject)) {
            return NULL;
        }
        break;

    case IRP_MJ_WRITE:

        if (Fcb == NULL || Fcb->Identifier.Type != EXT2FCB ||
            IsFlagOn(Fcb->Flags, FCB_PAGE_FILE) ||
            IsFlagOn(IrpContext->MinorFunction, IRP_MN_COMPLETE)) {
            return NULL;
        }
        if (IsFlagOn(IrpContext->Irp->Flags, IRP_PAGING_IO)) {
            bNested = TRUE;
        }
        Length = IrpSp->Parameters.Write.Length;
        break;

    case IRP_MJ_SET_EA:
    case IRP_MJ_SET_VOLUME_INFORMATION:

        break;

    case IRP_MJ_FILE_SYSTEM_CONTROL:

        if (IrpContext->MinorFunction != IRP_MN_USER_FS_REQUEST) {
            return NULL;
        }
        switch (((PEXTENDED_IO_STACK_LOCATION)IrpSp)->
                Parameters.FileSystemControl.FsControlCode) {
        case FSCTL_SET_REPARSE_POINT:
        case FSCTL_DELETE_REPARSE_POINT:
        case FSCTL_MARK_VOLUME_DIRTY:
            break;
        default:
            return NULL;
        }
        break;

    default:
        return NULL;
    }

    /* the request can be completed, and the volume dismounted by another
       thread, before the lock is released */
    ObReferenceObject(Vcb->DeviceObject);
    Ext2JournalBegin(Vcb, Length, bNested);

    return Vcb;
}

VOID
Ext2JournalEndRequest(IN PEXT2_VCB Vcb)
{
    PDEVICE_OBJECT  DeviceObject = Vcb->DeviceObject;

    Ext2JournalEnd(Vcb);
    ObDereferenceObject(DeviceObject);
}

/* An asynchronous write of file data starts */
VOID
Ext2JournalDataStart(IN PEXT2_VCB Vcb)
{
    InterlockedIncrement(&Vcb->Journal.DataWrites);
}

/* It ends, maybe at DISPATCH_LEVEL */
VOID
Ext2JournalDataEnd(IN PEXT2_VCB Vcb)
{
    if (InterlockedDecrement(&Vcb->Journal.DataWrites) == 0) {
        KeSetEvent(&Vcb->Journal.DataWritten, 0, FALSE);
    }
}

static PEXT2_JOURNAL_STASH
Ext2JournalFindStash(
    IN PEXT2_VCB    Vcb,
    IN LONGLONG     Offset
)
{
    PLIST_ENTRY         Head, Link;
    PEXT2_JOURNAL_STASH Stash;

    Head = &Vcb->Journal.Stash[(Offset >> Vcb->IoUnitBits) &
                               (EXT2_JOURNAL_HASH - 1)];
    for (Link = Head->Flink; Link != Head; Link = Link->Flink) {
        Stash = CONTAINING_RECORD(Link, EXT2_JOURNAL_STASH, Link);
        if (Stash->Offset == Offset) {
            return Stash;
        }
    }

    return NULL;
}

/* A page of the volume stream is being written: keep what is not committed, and
   what is only in the log. The disk still has something else. */
NTSTATUS
Ext2JournalStash(
    IN PEXT2_VCB    Vcb,
    IN LONGLONG     Offset,
    IN ULONG        Length,
    IN PUCHAR       Buffer
)
{
    PEXT2_JOURNAL       Journal = &Vcb->Journal;
    PEXT2_JOURNAL_STASH Stash;
    LONGLONG            Lba, Mapped;
    ULONG               Size, Unit = (ULONG)Vcb->IoUnitSize;
    NTSTATUS            Status = STATUS_SUCCESS;

    ASSERT((Offset & (Unit - 1)) == 0);

    ExAcquireResourceExclusiveLite(&Journal->StashLock, TRUE);

    for (; Length > 0; Offset += Size, Buffer += Size, Length -= Size) {

        Size = min(Length, Unit);

        /* neither modified, nor waiting to be written to its final place */
        if ((!Ext2LookupVcbExtent(Vcb, Offset, &Lba, &Mapped) || Lba == -1) &&
            (!FsRtlLookupLargeMcbEntry(&Journal->Pending,
                                       (Offset >> Vcb->IoUnitBits) + 1,
                                       &Lba, NULL, NULL, NULL, NULL) ||
             Lba == -1)) {
            continue;
        }

        Stash = Ext2JournalFindStash(Vcb, Offset);
        if (Stash == NULL) {
            Stash = Ext2AllocatePool(NonPagedPool,
                                     FIELD_OFFSET(EXT2_JOURNAL_STASH, Data) +
                                     Unit, EXT2_JOURNAL_STASH_MAGIC);
            if (Stash == NULL) {
                /* the page stays dirty, and will be written again later */
                Status = STATUS_FILE_LOCK_CONFLICT;
                break;
            }
            Stash->Offset = Offset;
            InsertHeadList(&Journal->Stash[(Offset >> Vcb->IoUnitBits) &
                                           (EXT2_JOURNAL_HASH - 1)],
                           &Stash->Link);
            Journal->StashCount++;
        }
        Stash->Length = Size;
        RtlCopyMemory(Stash->Data, Buffer, Size);
    }

    ExReleaseResourceLite(&Journal->StashLock);

    return Status;
}

/* A page of the volume stream was read: give back what was kept. StashLock must
   be held since before the disk was read. */
VOID
Ext2JournalUnstash(
    IN PEXT2_VCB    Vcb,
    IN LONGLONG     Offset,
    IN ULONG        Length,
    OUT PUCHAR      Buffer
)
{
    PEXT2_JOURNAL_STASH Stash;
    ULONG               Size, Unit = (ULONG)Vcb->IoUnitSize;

    ASSERT((Offset & (Unit - 1)) == 0);

    for (; Length > 0; Offset += Size, Buffer += Size, Length -= Size) {
        Size = min(Length, Unit);
        Stash = Ext2JournalFindStash(Vcb, Offset);
        if (Stash != NULL) {
            RtlCopyMemory(Buffer, Stash->Data, min(Size, Stash->Length));
        }
    }
}

/* Blocks were freed. Vcb->MetaBlock must be held exclusive. */
VOID
Ext2JournalAddFreed(
    IN PEXT2_VCB    Vcb,
    IN ULONG        Block,
    IN ULONG        Number
)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    BOOLEAN         rc = FALSE;
    ULONG           Tries;

    for (Tries = 1; !rc && Tries <= 10; Tries++) {
        __try {
            rc = FsRtlAddLargeMcbEntry(&Journal->Freed,
                                       (LONGLONG)Block + 1,
                                       (LONGLONG)Block + 1, Number);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            rc = FALSE;
        }
        if (!rc) {
            Ext2Sleep(Tries * 100);
        }
    }

    /* These blocks are free, but not known as being still in use on the disk.
       Until the next commit, no block can be allocated. */
    if (!rc) {
        Vcb->TrimFailed = TRUE;
        Journal->FreedUnknown = IsVcbJournaling(Vcb);
    }

    Journal->FreedBlocks += Number;
}

/* Set the bits of the blocks that are free but can't be allocated, in the copy of
   a block bitmap that starts with First: those freed since the last commit, and
   those being trimmed. Vcb->MetaBlock must be held exclusive. */
VOID
Ext2JournalHideFreed(
    IN PEXT2_VCB    Vcb,
    IN ULONG        First,
    IN PRTL_BITMAP  Bitmap
)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    LONGLONG        Vbn, Lbn, Length;
    LONGLONG        Start = (LONGLONG)First + 1;
    LONGLONG        End = Start + Bitmap->SizeOfBitMap;

    Ext2TrimHideRequests(Vcb, First, Bitmap);

    /* without a journal, they can be reused at once */
    if (!Journal->FreedBlocks || !IsVcbJournaling(Vcb)) {
        return;
    }

    if (Journal->FreedUnknown) {
        RtlSetAllBits(Bitmap);
        return;
    }

    for (Vbn = Start; Vbn < End; Vbn += Length) {

        if (!FsRtlLookupLargeMcbEntry(&Journal->Freed, Vbn, &Lbn, &Length,
                                      NULL, NULL, NULL) || Length <= 0) {
            break;
        }
        if (Lbn != -1) {
            RtlSetBits(Bitmap, (ULONG)(Vbn - Start),
                       (ULONG)min(Length, End - Vbn));
        }
    }
}

/* Is all the metadata on the disk, without considering the cache of the disk ?
   Journal.Lock must be held exclusive. */
BOOLEAN
Ext2IsMetadataWritten(IN PEXT2_VCB Vcb)
{
    return (Vcb->Journal.PendingBlocks == 0 &&
            Ext2JournalCountBlocks(Vcb) == 0);
}

/* Write what Ext2FlushVcb had to skip, when nothing is journaled yet. Used by
   the recovery of the journal, before it's marked as empty. */
NTSTATUS
Ext2WriteRemainingMetadata(IN PEXT2_VCB Vcb)
{
    EXT2_JOURNAL_CURSOR Cursor;
    PVOID               Buffer;
    ULONG               Blocks = max(EXT2_JOURNAL_BUFFER_SIZE >> BLOCK_BITS, 1);
    NTSTATUS            Status;

    if (IsVcbJournaling(Vcb) || Ext2JournalCountBlocks(Vcb) == 0) {
        return STATUS_SUCCESS;
    }

    Buffer = Ext2AllocatePool(NonPagedPool, (SIZE_T)Blocks << BLOCK_BITS,
                              EXT2_JOURNAL_MAGIC);
    if (Buffer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Ext2JournalInitCursor(Vcb, &Cursor);
    Status = Ext2JournalWriteHome(Vcb, &Cursor, Buffer, Blocks);
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalFlush(Vcb);
    }
    if (NT_SUCCESS(Status)) {
        Ext2ClearAllExtents(&Vcb->Extents);
        InterlockedExchange(&Vcb->MetadataDirty, 0);
    }

    Ext2FreePool(Buffer, EXT2_JOURNAL_MAGIC);

    return Status;
}

/* Find where the journal file is on the disk */
static NTSTATUS
Ext2JournalMapLog(
    IN PEXT2_VCB    Vcb,
    IN PEXT2_MCB    Jcb
)
{
    PEXT2_JOURNAL       Journal = &Vcb->Journal;
    PEXT2_JOURNAL_RUN   Runs;
    PEXT2_EXTENT        Chain, Extent;
    ULONGLONG           Offset = 0, Size = Jcb->Inode.i_size;
    ULONG               Length, Total, Max = 0;
    NTSTATUS            Status = STATUS_SUCCESS;

    if (Size == 0 || (Size & (BLOCK_SIZE - 1)) ||
        (Size >> BLOCK_BITS) > 0x7FFFFFFF) {
        return STATUS_DISK_CORRUPT_ERROR;
    }

    while (Offset < Size) {

        Length = (ULONG)min(Size - Offset, 0x10000000);
        Chain = NULL;
        Status = Ext2BuildExtents(NULL, Vcb, Jcb, Offset, Length,
                                  FALSE, &Chain);

        for (Extent = Chain, Total = 0;
             NT_SUCCESS(Status) && Extent != NULL;
             Extent = Extent->Next) {

            /* there must not be any hole */
            if (Extent->Offset != Total ||
                (Extent->Length & (BLOCK_SIZE - 1))) {
                break;
            }
            Total += Extent->Length;

            if (Journal->RunCount == Max) {
                Max = Max ? Max * 2 : 64;
                Runs = Ext2AllocatePool(NonPagedPool,
                                        Max * sizeof(EXT2_JOURNAL_RUN),
                                        EXT2_JOURNAL_MAGIC);
                if (Runs == NULL) {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    break;
                }
                if (Journal->Runs) {
                    RtlCopyMemory(Runs, Journal->Runs, Journal->RunCount *
                                  sizeof(EXT2_JOURNAL_RUN));
                    Ext2FreePool(Journal->Runs, EXT2_JOURNAL_MAGIC);
                }
                Journal->Runs = Runs;
            }

            Runs = &Journal->Runs[Journal->RunCount++];
            Runs->LogBlock = (ULONG)((Offset + Extent->Offset) >> BLOCK_BITS);
            Runs->DiskBlock = (ULONGLONG)Extent->Lba >> BLOCK_BITS;
            Runs->Count = Extent->Length >> BLOCK_BITS;
        }

        if (Chain) {
            Ext2DestroyExtentChain(Chain);
        }
        if (NT_SUCCESS(Status) && Total != Length) {
            Status = STATUS_DISK_CORRUPT_ERROR;
        }
        if (!NT_SUCCESS(Status)) {
            break;
        }

        Offset += Length;
    }

    Journal->LogBlocks = (ULONG)(Size >> BLOCK_BITS);

    return Status;
}

static VOID
Ext2JournalFreeBuffers(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;

    if (Journal->Runs) {
        Ext2FreePool(Journal->Runs, EXT2_JOURNAL_MAGIC);
        Journal->Runs = NULL;
    }
    Journal->RunCount = 0;

    if (Journal->Jsb) {
        Ext2FreePool(Journal->Jsb, EXT2_JOURNAL_MAGIC);
        Journal->Jsb = NULL;
    }

    if (Journal->Super) {
        Ext2FreePool(Journal->Super, EXT2_JOURNAL_MAGIC);
        Journal->Super = NULL;
    }

    if (Journal->Buffer) {
        Ext2FreePool(Journal->Buffer, EXT2_JOURNAL_MAGIC);
        Journal->Buffer = NULL;
    }

    if (Journal->Irp) {
        IoFreeIrp(Journal->Irp);
        Journal->Irp = NULL;
    }

    if (Journal->Mdl) {
        IoFreeMdl(Journal->Mdl);
        Journal->Mdl = NULL;
    }
}

/* Start journaling if the volume has a journal that this driver knows how to
   write. Otherwise the metadata is written as on ext2. */
NTSTATUS
Ext2JournalSetup(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    PEXT2_MCB       Jcb = NULL;
    NTSTATUS        Status;

    if (!Vcb->IsExt3fs || IsVcbReadOnly(Vcb) || IsVcbJournaling(Vcb) ||
        IsFlagOn(Vcb->Flags, VCB_JOURNAL_RECOVER) ||
        IsFlagOn(Vcb->SuperBlock->s_feature_incompat,
                 EXT3_FEATURE_INCOMPAT_RECOVER) ||
        Vcb->SuperBlock->s_journal_inum == 0 ||
        Vcb->SuperBlock->s_journal_dev != 0 ||
        TOTAL_BLOCKS > 0xFFFFFFFF) {
        return STATUS_NOT_SUPPORTED;
    }

    Ext2JournalSetDeadline(Vcb, EXT2_JOURNAL_RETRY_LAST);

    /* includes the journal superblock if it was modified by the recovery */
    Status = Ext2WriteRemainingMetadata(Vcb);
    if (!NT_SUCCESS(Status)) {
        goto errorout;
    }

    Journal->BufferBlocks = max(EXT2_JOURNAL_BUFFER_SIZE >> BLOCK_BITS, 4);
    Journal->Buffer = Ext2AllocatePool(NonPagedPool,
                                       (SIZE_T)Journal->BufferBlocks <<
                                       BLOCK_BITS, EXT2_JOURNAL_MAGIC);
    Journal->Jsb = Ext2AllocatePool(NonPagedPool, BLOCK_SIZE,
                                    EXT2_JOURNAL_MAGIC);
    Journal->Super = Ext2AllocatePool(NonPagedPool, sizeof(*Journal->Super),
                                      EXT2_JOURNAL_MAGIC);
    if (Journal->Buffer == NULL || Journal->Jsb == NULL ||
        Journal->Super == NULL) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto errorout;
    }

    Journal->Irp = IoAllocateIrp(Vcb->TargetDeviceObject->StackSize, FALSE);
    Journal->Mdl = IoAllocateMdl(Journal->Buffer,
                                 (Journal->BufferBlocks << BLOCK_BITS) + PAGE_SIZE,
                                 FALSE, FALSE, NULL);
    if (Journal->Irp == NULL || Journal->Mdl == NULL) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto errorout;
    }

    Jcb = Ext2LoadInternalJournal(Vcb, Vcb->SuperBlock->s_journal_inum);
    if (Jcb == NULL) {
        Status = STATUS_DISK_CORRUPT_ERROR;
        goto errorout;
    }

    Status = Ext2JournalMapLog(Vcb, Jcb);
    if (NT_SUCCESS(Status)) {
        Status = Ext2JournalReadJsb(Vcb);
    }

errorout:

    if (Jcb) {
        Ext2FreeMcb(Vcb, Jcb);
    }

    if (NT_SUCCESS(Status)) {
        Journal->State = EXT2_JOURNAL_CLEAN;
    } else if (Journal->WriteFailed || IsMemoryMissing(Status)) {
        /* Don't write without the journal to a disk that refuses writes, or only
           because memory was missing when the volume was mounted */
        Ext2JournalAbort(Vcb, Status);
    } else {
        DbgPrint("Ext2Fsd: metadata won't be journaled (%xh).\n", Status);
        Ext2JournalFreeBuffers(Vcb);
    }

    return Status;
}

/* May raise an exception if there is not enough memory */
VOID
Ext2JournalInitialize(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;
    ULONG           i;

    RtlZeroMemory(Journal, sizeof(EXT2_JOURNAL));

    FsRtlInitializeLargeMcb(&Journal->Freed, PagedPool);
    __try {
        FsRtlInitializeLargeMcb(&Journal->Pending, PagedPool);
    } __finally {
        if (AbnormalTermination()) {
            FsRtlUninitializeLargeMcb(&Journal->Freed);
        }
    }
    ExInitializeResourceLite(&Journal->Lock);
    ExInitializeResourceLite(&Journal->StashLock);
    KeInitializeEvent(&Journal->DataWritten, NotificationEvent, FALSE);
    Ext2TrimInitialize(Vcb);
    for (i = 0; i < EXT2_JOURNAL_HASH; i++) {
        InitializeListHead(&Journal->Stash[i]);
    }
    Journal->Initialized = TRUE;
}

VOID
Ext2JournalDestroy(IN PEXT2_VCB Vcb)
{
    PEXT2_JOURNAL   Journal = &Vcb->Journal;

    if (!Journal->Initialized) {
        return;
    }

    /* another thread could still be in Ext2JournalEndRequest */
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&Journal->Lock, TRUE);
    ExReleaseResourceLite(&Journal->Lock);
    KeLeaveCriticalRegion();

    Ext2JournalDropStash(Vcb);
    Ext2JournalFreeBuffers(Vcb);
    FsRtlUninitializeLargeMcb(&Journal->Pending);
    Ext2TrimDestroy(Vcb);
    FsRtlUninitializeLargeMcb(&Journal->Freed);
    ExDeleteResourceLite(&Journal->StashLock);
    ExDeleteResourceLite(&Journal->Lock);
    Journal->Initialized = FALSE;
}
