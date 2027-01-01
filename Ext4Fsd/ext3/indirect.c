/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             indirect.c
 * PROGRAMMER:       Matt Wu <mattwu@163.com>
 * HOMEPAGE:         http://www.ext2fsd.com
 * UPDATE HISTORY:
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"

/* GLOBALS *****************************************************************/

extern PEXT2_GLOBAL Ext2Global;

/* DEFINITIONS *************************************************************/

#ifdef ALLOC_PRAGMA
#endif


/* An index block stays pinned while blocks are allocated. If the blocks are smaller than
   a page, the bitmap that sb_getblk reads then can be in the same page, so in the same
   Bcb: CcSetBcbOwnerPointer would give both references of this thread to the bitmap, and
   CcUnpinData would stop Windows with RESOURCE_NOT_OWNED (0xE3). So this pin gets an owner
   of its own at once: the address of the Bcb pointer, on the stack of the caller */

static BOOLEAN
Ext2PinIndex(
    IN PFILE_OBJECT     Volume,
    IN PLARGE_INTEGER   Offset,
    IN ULONG            Length,
    OUT PBCB *          Bcb,
    OUT PULONG *        Data
)
{
    BOOLEAN     rc = FALSE, bMissing;
    ULONG       Tries = 0;

    /* If memory is missing, don't stop in the middle of an operation: try again for
       ten seconds before the exception is given to the caller. */
    do {
        bMissing = FALSE;
        __try {
            rc = CcPinRead(Volume, Offset, Length, PIN_WAIT, (PVOID *)Bcb, (PVOID *)Data);
        } __except ((bMissing = (Tries < 200 &&
                                 (GetExceptionCode() == STATUS_INSUFFICIENT_RESOURCES ||
                                  GetExceptionCode() == STATUS_NO_MEMORY))) ?
                    EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
            Tries++;
            Ext2Sleep(50);
        }
    } while (bMissing);

    if (!rc) {
        return FALSE;
    }
    CcSetBcbOwnerPointer(*Bcb, (PVOID)((ERESOURCE_THREAD)Bcb | 0x3));

    return TRUE;
}

static VOID
Ext2UnpinIndex(IN OUT PBCB *Bcb)
{
    CcUnpinDataForThread(*Bcb, (ERESOURCE_THREAD)Bcb | 0x3);
    *Bcb = NULL;
}

/*
 * Nothing in an ext2 or ext3 volume marks a block as never written. If a file
 * became longer before its data was on the disk, it would have what a deleted
 * file has left there after a power cut. So the new blocks of a file without
 * extents are only promised: they are counted, and allocated when the data is
 * written to the disk. Until then the file has a hole there, that is read as
 * zeros.
 */

BOOLEAN
Ext2CanPromise(
    IN PEXT2_VCB    Vcb,
    IN PEXT2_MCB    Mcb
)
{
    return !INODE_HAS_EXTENT(&Mcb->Inode) && !IsMcbDirectory(Mcb) &&
           !IsMcbSpecialFile(Mcb) && !IsInodeEncrypted(Vcb, &Mcb->Inode);
}

/* How many index blocks start before the block Index of a file ? */
static ULONGLONG
Ext2CountIndex(
    IN PEXT2_VCB    Vcb,
    IN ULONGLONG    Index
)
{
    ULONGLONG   Slots = BLOCK_SIZE / 4;
    ULONGLONG   Count, Part;

    if (Index <= EXT2_NDIR_BLOCKS) {
        return 0;
    }
    Index -= EXT2_NDIR_BLOCKS;
    Count = 1;

    if (Index <= Slots) {
        return Count;
    }
    Index -= Slots;
    Part = min(Index, Slots * Slots);
    Count += 1 + (Part + Slots - 1) / Slots;

    if (Index <= Slots * Slots) {
        return Count;
    }
    Index -= Slots * Slots;
    Count += 1 + (Index + Slots * Slots - 1) / (Slots * Slots) +
             (Index + Slots - 1) / Slots;

    return Count;
}

/* Keep blocks free for a file from Start to End. Fails if the volume is full,
   since a program can't get an error any more when the cache is written. The
   caller owns both resources of the file, so none of its pages are written. */
NTSTATUS
Ext2PromiseBlocks(
    IN PEXT2_VCB    Vcb,
    IN PEXT2_MCB    Mcb,
    IN ULONG        Start,
    IN ULONG        End
)
{
    ULONGLONG   Index, Wanted;
    ULONG       First;
    NTSTATUS    Status = STATUS_SUCCESS;

    if (End > Vcb->max_data_blocks) {
        return STATUS_INVALID_PARAMETER;
    }

    /* all was written: start again from the end of the file */
    if (Mcb->Promised == 0) {
        InterlockedExchangeAdd(&Vcb->Promised, -(LONG)Mcb->PromisedIndex);
        Mcb->PromisedIndex = 0;
        Mcb->PromisedStart = Mcb->PromisedEnd = Start;
    }

    First = max(Mcb->PromisedEnd, Start);
    if (End > First) {

        Index = Ext2CountIndex(Vcb, End) -
                Ext2CountIndex(Vcb, Mcb->PromisedStart);
        if (Mcb->PromisedStart > EXT2_NDIR_BLOCKS &&
            !Ext2IsRangeMapped(Vcb, Mcb,
                ((LONGLONG)Mcb->PromisedStart - 1) << BLOCK_BITS, 1)) {
            /* there is a hole before, maybe also in the index blocks */
            Index += 3;
        }
        Index = max(Index, Mcb->PromisedIndex);
        Wanted = (ULONGLONG)(End - First) + Index - Mcb->PromisedIndex;

        /* Ext2NewBlock looks at the free blocks with this lock */
        ExAcquireResourceExclusiveLite(&Vcb->MetaBlock, TRUE);
        if (Wanted + (IsVcbJournaling(Vcb) ? Vcb->Journal.FreedBlocks : 0) >
            Ext2AvailableBlocks(Vcb) || Wanted > MAXLONG) {
            Status = STATUS_DISK_FULL;
        } else {
            InterlockedExchangeAdd(&Vcb->Promised, (LONG)Wanted);
        }
        ExReleaseResourceLite(&Vcb->MetaBlock);

        if (NT_SUCCESS(Status)) {
            Mcb->Promised += End - First;
            Mcb->PromisedIndex = (ULONG)Index;
            Mcb->PromisedEnd = End;
        }
    }

    return Status;
}

/* The file was made shorter, it has now End blocks. Or it's not used any more
   and End is 0. None of its pages are being written. */
VOID
Ext2ForgetPromise(
    IN PEXT2_VCB    Vcb,
    IN PEXT2_MCB    Mcb,
    IN ULONG        End
)
{
    ULONGLONG   Block;
    ULONG       i, Mapped, Count = 0;

    if (Mcb->PromisedEnd > End) {

        for (i = Mcb->PromisedStart; i < End && Mcb->Promised; i += Mapped) {
            Block = Mapped = 0;
            if (!IsZoneInited(Mcb) ||
                !Ext2LookupBlockExtent(Vcb, Mcb, i, &Block, &Mapped)) {
                /* nothing is known about what follows */
                Mapped = End - i;
                Block = 0;
            }
            Mapped = min(max(Mapped, 1), End - i);
            if (Block == 0) {
                Count += Mapped;
            }
        }
        Count = min(Count, Mcb->Promised);

        InterlockedExchangeAdd(&Vcb->Promised,
                               -(LONG)(Mcb->Promised - Count));
        Mcb->Promised = Count;
        Mcb->PromisedEnd = max(End, Mcb->PromisedStart);

        if (Count == 0) {
            InterlockedExchangeAdd(&Vcb->Promised, -(LONG)Mcb->PromisedIndex);
            Mcb->PromisedIndex = 0;
        }
    }
}

/* Were these blocks of a file promised ? Number becomes smaller if it's not the
   same for all of them. With Layer > 0, these are index blocks: each of them has
   max_blocks_per_layer[Layer] blocks of the file, and Base is in the first. */
static BOOLEAN
Ext2IsPromised(
    IN PEXT2_VCB    Vcb,
    IN PEXT2_MCB    Mcb,
    IN ULONG        Layer,
    IN ULONG        Base,
    IN OUT PULONG   Number
)
{
    ULONGLONG   First = 0, Unit = 1;
    ULONGLONG   Start = Mcb->PromisedStart, End = Mcb->PromisedEnd;
    ULONG       Left = Mcb->Promised;
    ULONG       i;

    if (Mcb->Promised == 0) {
        return FALSE;
    }

    if (Layer > 0) {
        for (i = 0; i < Layer; i++) {
            First += Vcb->max_blocks_per_layer[i];
        }
        Unit = Vcb->max_blocks_per_layer[Layer];
        Left = Mcb->PromisedIndex;
    }
    if (Left == 0 || End <= First) {
        return FALSE;
    }

    Start = (Start > First) ? (Start - First) / Unit : 0;
    End = (End - First + Unit - 1) / Unit;
    Base = (ULONG)((Base - First) / Unit);

    if (Base >= End) {
        return FALSE;
    }
    if (Base < Start) {
        *Number = (ULONG)min(*Number, Start - Base);
        return FALSE;
    }
    *Number = (ULONG)min(*Number, End - Base);
    *Number = min(*Number, Left);

    return TRUE;
}

/* Blocks that were promised are allocated */
static VOID
Ext2KeepPromise(
    IN PEXT2_VCB    Vcb,
    IN PEXT2_MCB    Mcb,
    IN ULONG        Layer,
    IN ULONG        Number
)
{
    if (Layer > 0) {
        Mcb->PromisedIndex -= Number;
    } else {
        Mcb->Promised -= Number;
        if (Mcb->Promised == 0) {
            Number += Mcb->PromisedIndex;
            Mcb->PromisedIndex = 0;
        }
    }
    InterlockedExchangeAdd(&Vcb->Promised, -(LONG)Number);
}

/* Allocate blocks of a file for data that is being written. Pages of the cache
   can be written by several threads. */
NTSTATUS
Ext2AllocateIndirect(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN ULONG                Index,
    OUT PULONG              pBlock,
    IN OUT PULONG           Number
)
{
    LARGE_INTEGER   Size;
    ULONG           End;
    NTSTATUS        Status;

    ExAcquireResourceExclusiveLite(&Vcb->PromiseLock, TRUE);
    __try {

        /* all of them at once. What is missing then is tried again below. */
        if (Index < Vcb->max_data_blocks) {
            End = Index + min(*Number, Vcb->max_data_blocks - Index);
            if (End > Index + 1) {
                Ext2ExpandIndirect(IrpContext, Vcb, Mcb, Index, End, &Size);
            }
        }

        Status = Ext2MapIndirect(IrpContext, Vcb, Mcb, Index, TRUE,
                                 pBlock, Number);

    } __finally {
        ExReleaseResourceLite(&Vcb->PromiseLock);
    }

    return Status;
}

NTSTATUS
Ext2ExpandLast(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN ULONG                Base,
    IN ULONG                Layer,
    IN PULONG *             Data,
    IN PULONG               Hint,
    IN PULONG               Block,
    IN OUT PULONG           Number
)
{
    PULONG      pData = NULL;
    ULONG       i;
    BOOLEAN     bPromised;
    NTSTATUS    Status = STATUS_SUCCESS;

    /* otherwise the block of the last call would be freed after an error */
    *Block = 0;

    if (Layer > 0 || IsMcbDirectory(Mcb)) {

        /* allocate buffer for new block */
        pData = (ULONG *) Ext2AllocatePool(
                    PagedPool,
                    BLOCK_SIZE,
                    EXT2_DATA_MAGIC
                );
        if (!pData) {
            DEBUG(DL_ERR, ( "Ex2ExpandBlock: failed to allocate memory for Data.\n"));
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto errorout;
        }
        RtlZeroMemory(pData, BLOCK_SIZE);
        INC_MEM_COUNT(PS_BLOCK_DATA, pData, BLOCK_SIZE);
    }

    /* The volume can have no other free blocks than those that were promised. The
       caller asks again for what follows them. */
    bPromised = Ext2IsPromised(Vcb, Mcb, Layer, Base, Number);
    if (IrpContext) {
        if (bPromised) {
            SetFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_PROMISED);
        } else {
            ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_PROMISED);
        }
    }

    /* allocate block from disk */
    Status = Ext2NewBlock(
                 IrpContext,
                 Vcb,
                 (Mcb->Inode.i_ino - 1) / BLOCKS_PER_GROUP,
                 *Hint,
                 Block,
                 Number
             );

    if (IrpContext) {
        ClearFlag(IrpContext->Flags, IRP_CONTEXT_FLAG_PROMISED);
    }

    if (!NT_SUCCESS(Status)) {
        goto errorout;
    }

    if (bPromised) {
        Ext2KeepPromise(Vcb, Mcb, Layer, *Number);
    }

    /* increase inode i_blocks */
    Mcb->Inode.i_blocks += (*Number << (BLOCK_BITS - 9));

    if (Layer == 0) {

        if (IsMcbDirectory(Mcb)) {
            /* for directory we need initialize it's entry structure */
            PEXT2_DIR_ENTRY2 pEntry;
            pEntry = (PEXT2_DIR_ENTRY2) pData;
            pEntry->rec_len = (USHORT)(BLOCK_SIZE);
            ASSERT(*Number == 1);
            Ext2SaveBlock(IrpContext, Vcb, *Block, (PVOID)pData);
        }

        /* add new Extent into Mcb */
        if (!Ext2AddBlockExtent(Vcb, Mcb, Base, (*Block), *Number)) {
            DbgBreak();
            ClearFlag(Mcb->Flags, MCB_ZONE_INITED);
            Ext2ClearAllExtents(&Mcb->Extents);
        }

    } else {

        /* zero the content of all meta blocks */
        for (i = 0; i < *Number; i++) {
            Ext2SaveBlock(IrpContext, Vcb, *Block + i, (PVOID)pData);
            /* add block to meta extents */
            if (!Ext2AddMcbMetaExts(Vcb, Mcb, *Block + i, 1)) {
                DbgBreak();
                Ext2Sleep(500);
                Ext2AddMcbMetaExts(Vcb, Mcb, *Block + i, 1);
            }
        }
    }

errorout:

    if (NT_SUCCESS(Status)) {
        *Hint = *Block + *Number;
        if (Data) {
            *Data = pData;
            ASSERT(*Number == 1);
        } else {
            if (pData) {
                Ext2FreePool(pData, EXT2_DATA_MAGIC);
                DEC_MEM_COUNT(PS_BLOCK_DATA, pData, BLOCK_SIZE);
            }
        }
    } else {
        if (pData) {
            Ext2FreePool(pData, EXT2_DATA_MAGIC);
            DEC_MEM_COUNT(PS_BLOCK_DATA, pData, BLOCK_SIZE);
        }
        if (*Block) {
            Ext2FreeBlock(IrpContext, Vcb, *Block, *Number);
            Mcb->Inode.i_blocks -= (*Number << (BLOCK_BITS - 9));
            *Block = 0;
        }
    }

    return Status;
}

NTSTATUS
Ext2GetBlock(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN ULONG                Base,
    IN ULONG                Layer,
    IN ULONG                Start,
    IN ULONG                SizeArray,
    IN PULONG               BlockArray,
    IN BOOLEAN              bAlloc,
    IN OUT PULONG           Hint,
    OUT PULONG              Block,
    OUT PULONG              Number
)
{
    NTSTATUS    Status = STATUS_SUCCESS;
    PBCB        Bcb = NULL;
    PULONG      pData = NULL;
    ULONG       Slot = 0, i = 0;
    ULONG       Unit = 1;

    LARGE_INTEGER Offset;

    if (Layer == 0) {

        *Number = 1;
        if (BlockArray[0] == 0 && bAlloc) {

            /* now allocate new block */
            Status = Ext2ExpandLast(
                         IrpContext,
                         Vcb,
                         Mcb,
                         Base,
                         Layer,
                         NULL,
                         Hint,
                         &BlockArray[0],
                         Number
                     );

            if (!NT_SUCCESS(Status)) {
                goto errorout;
            }
        } else {
            /* check the block is valid or not */
            if (BlockArray[0] >= TOTAL_BLOCKS) {
                DbgBreak();
                Status = STATUS_DISK_CORRUPT_ERROR;
                goto errorout;
            }
        }

        *Block = BlockArray[0];
        for (i=1; i < SizeArray; i++) {
            if (BlockArray[i] == BlockArray[i-1] + 1) {
                *Number = *Number + 1;
            } else {
                break;
            }
        }
        *Hint = BlockArray[*Number - 1];

    } else if (Layer <= 3) {

        /* check the block is valid or not */
        if (BlockArray[0] == 0 || BlockArray[0] >= TOTAL_BLOCKS) {
            DbgBreak();
            Status = STATUS_DISK_CORRUPT_ERROR;
            goto errorout;
        }

        /* add block to meta extents */
        if (!Ext2AddMcbMetaExts(Vcb, Mcb, BlockArray[0], 1)) {
            DbgBreak();
            Ext2Sleep(500);
            Ext2AddMcbMetaExts(Vcb, Mcb, BlockArray[0], 1);
        }

        /* map memory in cache for the index block */
        Offset.QuadPart = ((LONGLONG)BlockArray[0]) << BLOCK_BITS;
        if (!Ext2PinIndex(Vcb->Volume, &Offset, BLOCK_SIZE, &Bcb, &pData)) {

            DEBUG(DL_ERR, ( "Ext2GetBlock: Failed to PinLock block: %xh ...\n",
                            BlockArray[0] ));
            Status = STATUS_CANT_WAIT;
            goto errorout;
        }

        if (Layer > 1) {
            Unit = Vcb->max_blocks_per_layer[Layer - 1];
        } else {
            Unit = 1;
        }

        Slot  = Start / Unit;
        Start = Start % Unit;

        if (pData[Slot] == 0) {

            if (bAlloc) {

                /* we need allocate new block and zero all data in case
                   it's an in-direct block. Index stores the new block no.
                   It's a data block when Layer is 1: zeros that the cache of
                   the volume writes later would replace the data. */
                ULONG   Count = 1;
                Status = Ext2ExpandLast(
                             IrpContext,
                             Vcb,
                             Mcb,
                             Base,
                             Layer - 1,
                             NULL,
                             Hint,
                             &pData[Slot],
                             &Count
                         );

                if (!NT_SUCCESS(Status)) {
                    goto errorout;
                }

                /* refresh hint block */
                *Hint = pData[Slot];

                /* set dirty bit to notify system to flush */
                CcSetDirtyPinnedData(Bcb, NULL );
                SetFlag(Vcb->Volume->Flags, FO_FILE_MODIFIED);
                if (!Ext2AddVcbExtent(Vcb, Offset.QuadPart,
                                      (LONGLONG)BLOCK_SIZE)) {
                    DbgBreak();
                    Ext2Sleep(100);
                    if (!Ext2AddVcbExtent(Vcb, Offset.QuadPart,
                                          (LONGLONG)BLOCK_SIZE)) {
                        Status = STATUS_INSUFFICIENT_RESOURCES;
                        goto errorout;
                    }
                }

                /* save inode information here */
                Ext2SaveInode(IrpContext, Vcb, &Mcb->Inode);

            } else {

                *Number = 1;

                if (Layer == 1) {
                    for (i = Slot + 1; i < BLOCK_SIZE/4; i++) {
                        if (pData[i] == 0) {
                            *Number = *Number + 1;
                        } else {
                            break;
                        }
                    }
                } else if (Layer == 2) {
                    *Number = BLOCK_SIZE/4 - Start;
                } else {
                    *Number = BLOCK_SIZE/4;
                }

                goto errorout;
            }
        }

        /* transfer to next recursion call */
        Status = Ext2GetBlock(
                     IrpContext,
                     Vcb,
                     Mcb,
                     Base,
                     Layer - 1,
                     Start,
                     BLOCK_SIZE/4 - Slot,
                     &pData[Slot],
                     bAlloc,
                     Hint,
                     Block,
                     Number
                 );

        if (!NT_SUCCESS(Status)) {
            goto errorout;
        }
    }

errorout:

    /* free the memory of pData */
    if (Bcb) {
        Ext2UnpinIndex(&Bcb);
    }

    if (!NT_SUCCESS(Status)) {
        *Block = 0;
    }

    return Status;
}


NTSTATUS
Ext2ExpandBlock(
    IN PEXT2_IRP_CONTEXT IrpContext,
    IN PEXT2_VCB         Vcb,
    IN PEXT2_MCB         Mcb,
    IN ULONG             Base,
    IN ULONG             Layer,
    IN ULONG             Start,
    IN ULONG             SizeArray,
    IN PULONG            BlockArray,
    IN PULONG            Hint,
    IN PULONG            Extra
)
{
    ULONG       i = 0;
    ULONG       j;
    ULONG       Slot;
    ULONG       Block = 0;
    LARGE_INTEGER Offset;

    PBCB        Bcb = NULL;
    PULONG      pData = NULL;
    ULONG       Skip = 0;

    ULONG       Number;
    ULONG       Wanted;

    NTSTATUS    Status = STATUS_SUCCESS;

    if (Layer == 1) {

        /*
         * try to make all leaf block continuous to avoid fragments
         */

        Slot = min(SizeArray, ((*Extra + (Start & (BLOCK_SIZE/4 - 1))) * 4 / BLOCK_SIZE));
        DEBUG(DL_BLK, ("Ext2ExpandBlock: SizeArray=%xh Extra=%xh Start=%xh %xh\n",
                       SizeArray, *Extra, Start, Slot ));

        i = 0;
        while (i < Slot) {

            for (Number = 0; i + Number < Slot &&
                             BlockArray[i + Number] == 0; Number++);
            if (Number == 0) {
                i++;
                continue;
            }

            Status = Ext2ExpandLast(
                         IrpContext,
                         Vcb,
                         Mcb,
                         Base + i * (BLOCK_SIZE/4),
                         Layer,
                         NULL,
                         Hint,
                         &Block,
                         &Number
                     );
            if (!NT_SUCCESS(Status)) {
                goto errorout;
            }

            ASSERT(Number > 0);
            while (Number) {
                BlockArray[i++] = Block++;
                Number--;
            }
        }

    } else if (Layer == 0) {

        /*
         * bulk allocation for inode data blocks
         */

        i = 0;

        while (*Extra && i < SizeArray) {

            Wanted = 0;
            Number = 1;

            for (j = i; j < SizeArray && j < i + *Extra; j++) {

                if (BlockArray[j] >= TOTAL_BLOCKS) {
                    DbgBreak();
                    BlockArray[j] = 0;
                }

                if (BlockArray[j] == 0) {
                    Wanted += 1;
                } else {
                    break;
                }
            }

            if (Wanted == 0) {

                /* add block extent into Mcb */
                ASSERT(BlockArray[i] != 0);
                if (!Ext2AddBlockExtent(Vcb, Mcb, Base + i, BlockArray[i], 1)) {
                    DbgBreak();
                    ClearFlag(Mcb->Flags, MCB_ZONE_INITED);
                    Ext2ClearAllExtents(&Mcb->Extents);
                }

            } else {

                Number = Wanted;
                Status = Ext2ExpandLast(
                             IrpContext,
                             Vcb,
                             Mcb,
                             Base + i,
                             0,
                             NULL,
                             Hint,
                             &Block,
                             &Number
                         );
                if (!NT_SUCCESS(Status)) {
                    goto errorout;
                }

                ASSERT(Number > 0);
                for (j = 0; j < Number; j++) {
                    BlockArray[i + j] = Block++;
                }
            }

            *Extra -= Number;
            i += Number;
        }

        goto errorout;
    }


    /*
     * only for meta blocks allocation
     */

    for (i = 0; *Extra && i < SizeArray; i++) {

        if (Layer <= 3) {

            if (BlockArray[i] >= TOTAL_BLOCKS) {
                DbgBreak();
                BlockArray[i] = 0;
            }

            if (BlockArray[i] == 0) {
                Number = 1;
                Status = Ext2ExpandLast(
                             IrpContext,
                             Vcb,
                             Mcb,
                             Base + i * Vcb->max_blocks_per_layer[Layer],
                             Layer,
                             &pData,
                             Hint,
                             &BlockArray[i],
                             &Number
                         );
                if (!NT_SUCCESS(Status)) {
                    goto errorout;
                }

            } else {

                Offset.QuadPart = (((LONGLONG)BlockArray[i]) << BLOCK_BITS);
                if (!Ext2PinIndex(Vcb->Volume, &Offset, BLOCK_SIZE, &Bcb, &pData)) {

                    DEBUG(DL_ERR, ( "Ext2ExpandInode: failed to PinLock offset :%I64xh...\n",
                                    Offset.QuadPart));
                    Status = STATUS_CANT_WAIT;
                    DbgBreak();
                    goto errorout;
                }

                /* add block to meta extents */
                if (!Ext2AddMcbMetaExts(Vcb, Mcb,  BlockArray[i], 1)) {
                    DbgBreak();
                    Ext2Sleep(500);
                    Ext2AddMcbMetaExts(Vcb, Mcb,  BlockArray[i], 1);
                }
            }

            Skip = Vcb->max_blocks_per_layer[Layer] * i;

            if (i == 0) {
                if (Layer > 1) {
                    Slot  = Start / Vcb->max_blocks_per_layer[Layer - 1];
                    Start = Start % Vcb->max_blocks_per_layer[Layer - 1];
                    Skip += Slot * Vcb->max_blocks_per_layer[Layer - 1];
                } else {
                    Slot  = Start;
                    Start = 0;
                    Skip += Slot;
                }
            } else {
                Start = 0;
                Slot  = 0;
            }

            Status = Ext2ExpandBlock(
                         IrpContext,
                         Vcb,
                         Mcb,
                         Base + Skip,
                         Layer - 1,
                         Start,
                         BLOCK_SIZE/4 - Slot,
                         &pData[Slot],
                         Hint,
                         Extra
                     );

            if (Bcb) {
                CcSetDirtyPinnedData(Bcb, NULL);
                if (!Ext2AddBlockExtent(Vcb, NULL,
                                        BlockArray[i],
                                        BlockArray[i], 1)) {
                    DbgBreak();
                    Ext2Sleep(500);
                    if (!Ext2AddBlockExtent(Vcb, NULL,
                                            BlockArray[i],
                                            BlockArray[i], 1)) {
                    }
                }
            } else {
                Ext2SaveBlock(IrpContext, Vcb, BlockArray[i], (PVOID)pData);
            }

            if (pData) {
                if (Bcb) {
                    Ext2UnpinIndex(&Bcb);
                } else {
                    Ext2FreePool(pData, EXT2_DATA_MAGIC);
                    DEC_MEM_COUNT(PS_BLOCK_DATA, pData, BLOCK_SIZE);
                }
                pData = NULL;
            }

            if (!NT_SUCCESS(Status)) {
                DbgBreak();
                break;
            }
        }
    }

errorout:

    return Status;
}

BOOLEAN
Ext2IsBlockEmpty(PULONG BlockArray, ULONG SizeArray)
{
    ULONG i = 0;
    for (i=0; i < SizeArray; i++) {
        if (BlockArray[i]) {
            break;
        }
    }
    return (i == SizeArray);
}


NTSTATUS
Ext2TruncateBlock(
    IN PEXT2_IRP_CONTEXT IrpContext,
    IN PEXT2_VCB         Vcb,
    IN PEXT2_MCB         Mcb,
    IN ULONG             Base,
    IN ULONG             Start,
    IN ULONG             Layer,
    IN ULONG             SizeArray,
    IN PULONG            BlockArray,
    IN PULONG            Extra
)
{
    NTSTATUS    Status = STATUS_SUCCESS;
    ULONG       i = 0;
    ULONG       Slot = 0;
    ULONG       Skip = 0;

    LONGLONG    Offset;
    PBCB        Bcb = NULL;
    PULONG      pData = NULL;

    ASSERT(Mcb != NULL);

    for (i = 0; i < SizeArray; i++) {

        if (Layer == 0) {

            ULONG   Number = 1;

            while (Extra &&  SizeArray > i + 1 && Number < *Extra) {

                if (BlockArray[SizeArray - i - 1] ==
                    BlockArray[SizeArray - i - 2] + 1) {

                    BlockArray[SizeArray - i - 1] = 0;
                    Number++;
                    SizeArray--;

                } else {
                    break;
                }
            }

            if (BlockArray[SizeArray - i - 1]) {

                Status = Ext2FreeBlock(IrpContext, Vcb, BlockArray[SizeArray - i - 1], Number);
                if (NT_SUCCESS(Status)) {
                    ASSERT(Mcb->Inode.i_blocks >= (Number << (BLOCK_BITS - 9)));
                    if (Mcb->Inode.i_blocks < (Number << (BLOCK_BITS - 9))) {
                        Mcb->Inode.i_blocks = 0;
                        DbgBreak();
                    } else {
                        Mcb->Inode.i_blocks -= (Number << (BLOCK_BITS - 9));
                    }
                    BlockArray[SizeArray - i - 1] = 0;
                }
            }

            if (Extra) {

                /* dec blocks count */
                ASSERT(*Extra >= Number);
                *Extra = *Extra - Number;

                /* remove block mapping frm Mcb Extents */
                if (!Ext2RemoveBlockExtent(Vcb, Mcb, Base + SizeArray - 1 - i, Number)) {
                    DbgBreak();
                    ClearFlag(Mcb->Flags, MCB_ZONE_INITED);
                    Ext2ClearAllExtents(&Mcb->Extents);
                }
            }

        } else {

            ASSERT(Layer <= 3);

            if (BlockArray[SizeArray - i - 1] >= TOTAL_BLOCKS) {
                DbgBreak();
                BlockArray[SizeArray - i - 1] = 0;
            }

            if (i == 0) {
                if (Layer > 1) {
                    Slot  = Start / Vcb->max_blocks_per_layer[Layer - 1];
                    Start = Start % Vcb->max_blocks_per_layer[Layer - 1];
                } else {
                    Slot  = Start;
                    Start = (BLOCK_SIZE / 4) - 1;
                }
            } else {
                Slot = Start = (BLOCK_SIZE / 4) - 1;
            }

            Skip = (SizeArray - i - 1) * Vcb->max_blocks_per_layer[Layer];

            if (BlockArray[SizeArray - i - 1]) {

                Offset = (LONGLONG) (BlockArray[SizeArray - i - 1]);
                Offset = Offset << BLOCK_BITS;

                if (!Ext2PinIndex(Vcb->Volume, (PLARGE_INTEGER)&Offset, BLOCK_SIZE, &Bcb, &pData)) {

                    DEBUG(DL_ERR, ( "Ext2TruncateBlock: PinLock failed on block %xh ...\n",
                                    BlockArray[SizeArray - i - 1]));
                    Status = STATUS_CANT_WAIT;
                    DbgBreak();
                    goto errorout;
                }

                Status = Ext2TruncateBlock(
                             IrpContext,
                             Vcb,
                             Mcb,
                             Base + Skip,
                             Start,
                             Layer - 1,
                             Slot + 1,
                             &pData[0],
                             Extra
                         );

                if (!NT_SUCCESS(Status)) {
                    break;
                }

                CcSetDirtyPinnedData(Bcb, NULL);
                Ext2AddVcbExtent(Vcb, Offset, (LONGLONG)BLOCK_SIZE);

                /* the blocks that stay can be promised without being allocated:
                   they still need this index block */
                if (*Extra || (Mcb->Promised == 0 &&
                               Ext2IsBlockEmpty(pData, BLOCK_SIZE/4))) {

                    /* Ext2TruncateBlock clears it. If this block stays in
                       MetaExts, it's freed again when the file is deleted,
                       even if another file uses it since. */
                    ULONG   Index = BlockArray[SizeArray - i - 1];

                    Ext2TruncateBlock(
                                 IrpContext,
                                 Vcb,
                                 Mcb,
                                 Base + Skip,    /* base */
                                 0,              /* start */
                                 0,              /* layer */
                                 1,
                                 &BlockArray[SizeArray - i - 1],
                                 NULL
                             );

                    if (!Ext2RemoveMcbMetaExts(Vcb, Mcb, Index, 1)) {
                        DbgBreak();
                        Ext2Sleep(500);
                        Ext2RemoveMcbMetaExts(Vcb, Mcb, Index, 1);
                    }
                }

                if (pData) {
                    Ext2UnpinIndex(&Bcb);
                    pData = NULL;
                }

            } else {

                if (Layer > 1) {
                    if (*Extra > Slot * Vcb->max_blocks_per_layer[Layer - 1] + Start + 1) {
                        *Extra -= (Slot * Vcb->max_blocks_per_layer[Layer - 1] + Start + 1);
                    } else {
                        *Extra  = 0;
                    }
                } else {
                    if (*Extra > Slot + 1) {
                        *Extra -= (Slot + 1);
                    } else {
                        *Extra  = 0;
                    }
                }

                if (!Ext2RemoveBlockExtent(Vcb, Mcb, Base + Skip, (Start + 1))) {
                    DbgBreak();
                    ClearFlag(Mcb->Flags, MCB_ZONE_INITED);
                    Ext2ClearAllExtents(&Mcb->Extents);
                }
            }
        }

        if (Extra && *Extra == 0) {
            break;
        }
    }

errorout:

    if (pData) {
        Ext2UnpinIndex(&Bcb);
    }

    return Status;
}

static NTSTATUS
Ext2MapIndirectLocked(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN ULONG                Index,
    IN BOOLEAN              bAlloc,
    OUT PULONG              pBlock,
    OUT PULONG              Number
)
{
    ULONG   Layer;
    ULONG   Slot;

    ULONG   Base = Index;

    NTSTATUS Status = STATUS_SUCCESS;

    *pBlock = 0;
    *Number = 0;

    for (Layer = 0; Layer < EXT2_BLOCK_TYPES; Layer++) {

        if (Index < Vcb->max_blocks_per_layer[Layer]) {

            ULONG   dwRet = 0, dwBlk = 0, dwHint = 0, dwArray = 0;

            Slot = (Layer==0) ? (Index):(Layer + EXT2_NDIR_BLOCKS - 1);
            dwBlk = Mcb->Inode.i_block[Slot];

            if (dwBlk == 0) {

                if (!bAlloc) {

                    *Number = 1;
                    goto errorout;

                } else {

                    if (Slot) {
                        dwHint = Mcb->Inode.i_block[Slot - 1];
                    }

                    /* allocate and zero block if necessary */
                    *Number = 1;
                    Status = Ext2ExpandLast(
                                 IrpContext,
                                 Vcb,
                                 Mcb,
                                 Base,
                                 Layer,
                                 NULL,
                                 &dwHint,
                                 &dwBlk,
                                 Number
                             );

                    if (!NT_SUCCESS(Status)) {
                        goto errorout;
                    }

                    /* save the it into inode*/
                    Mcb->Inode.i_block[Slot] = dwBlk;

                    /* save the inode */
                    if (!Ext2SaveInode(IrpContext, Vcb, &Mcb->Inode)) {
                        DbgBreak();
                        Status = STATUS_UNSUCCESSFUL;
                        goto errorout;
                    }
                }
            }

            if (Layer == 0) 
                dwArray = Vcb->max_blocks_per_layer[Layer] - Index;
            else
                dwArray = 1;

            /* querying block number of the index-th file block */
            Status = Ext2GetBlock(
                         IrpContext,
                         Vcb,
                         Mcb,
                         Base,
                         Layer,
                         Index,
                         dwArray,
                        &Mcb->Inode.i_block[Slot],
                         bAlloc,
                         &dwHint,
                         &dwRet,
                         Number
                     );

            if (NT_SUCCESS(Status)) {
                *pBlock = dwRet;
            }

            break;
        }

        Index -= Vcb->max_blocks_per_layer[Layer];
    }

errorout:

    return Status;
}

static NTSTATUS
Ext2ExpandIndirectLocked(
    PEXT2_IRP_CONTEXT IrpContext,
    PEXT2_VCB         Vcb,
    PEXT2_MCB         Mcb,
    ULONG             Start,
    ULONG             End,
    PLARGE_INTEGER    Size
)
{
    NTSTATUS Status = STATUS_SUCCESS;

    ULONG    Layer = 0;
    ULONG    Extra = 0;
    ULONG    Hint = 0;
    ULONG    Slot = 0;
    ULONG    Base = 0;

    Extra = End - Start;

	/* exceeds the biggest file size (indirect) */
    if (End > Vcb->max_data_blocks) {
        return STATUS_INVALID_PARAMETER;
    }

    for (Layer = 0; Layer < EXT2_BLOCK_TYPES && Extra; Layer++) {

        if (Start >= Vcb->max_blocks_per_layer[Layer]) {

            Base  += Vcb->max_blocks_per_layer[Layer];
            Start -= Vcb->max_blocks_per_layer[Layer];

        } else {

            /* get the slot in i_block array */
            if (Layer == 0) {
                Base = Slot = Start;
            } else {
                Slot = Layer + EXT2_NDIR_BLOCKS - 1;
            }

            /* set block hint to avoid fragments */
            if (Hint == 0) {
                if (Mcb->Inode.i_block[Slot] != 0) {
                    Hint = Mcb->Inode.i_block[Slot];
                } else if (Slot > 1) {
                    Hint = Mcb->Inode.i_block[Slot-1];
                }
            }

            /* now expand this slot */
            Status = Ext2ExpandBlock(
                         IrpContext,
                         Vcb,
                         Mcb,
                         Base,
                         Layer,
                         Start,
                         (Layer == 0) ? (Vcb->max_blocks_per_layer[Layer] - Start) : 1,
                         &Mcb->Inode.i_block[Slot],
                         &Hint,
                         &Extra
                     );
            if (!NT_SUCCESS(Status)) {
                break;
            }

            Start = 0;
            if (Layer == 0) {
                Base = 0;
            }
            Base += Vcb->max_blocks_per_layer[Layer];
        }
    }

    Size->QuadPart = ((LONGLONG)(End - Extra)) << BLOCK_BITS;

    /* save inode whatever it succeeds to expand or not */
    Ext2SaveInode(IrpContext, Vcb, &Mcb->Inode);

    return Status;
}

/* Do Extents and MetaExts have all the blocks of the file? Ext2InitializeZone
   stops at the end of the file, but there can be blocks after it. */
static BOOLEAN
Ext2AreAllBlocksKnown(
    IN PEXT2_VCB         Vcb,
    IN PEXT2_MCB         Mcb
    )
{
    PLARGE_MCB  Zones[2];
    ULONGLONG   Blocks = Mcb->Inode.i_file_acl ? 1 : 0;
    LONGLONG    Vba;
    LONGLONG    Lba;
    LONGLONG    Length;
    int         i, j;

    Zones[0] = &Mcb->Extents;
    Zones[1] = &Mcb->MetaExts;
    for (i = 0; i < 2; i++) {
        for (j = 0; FsRtlGetNextLargeMcbEntry(Zones[i], j, &Vba, &Lba, &Length); j++) {
            if (-1 != Lba && Vba != 0 && Length > 0)
                Blocks += Length;
        }
    }

    return (Blocks << (BLOCK_BITS - 9)) == (ULONGLONG)Mcb->Inode.i_blocks;
}

NTSTATUS
Ext2TruncateIndirectFast(
    PEXT2_IRP_CONTEXT IrpContext,
    PEXT2_VCB         Vcb,
    PEXT2_MCB         Mcb
    )
{
    LONGLONG            Vba;
    LONGLONG            Lba;
    LONGLONG            Length;
    NTSTATUS            Status = STATUS_SUCCESS;
    int                 i;

    /* try to load all indirect blocks if mcb zone is not initialized */
    if (!IsZoneInited(Mcb)) {
        Status = Ext2InitializeZone(IrpContext, Vcb, Mcb);
        if (!NT_SUCCESS(Status)) {
            DbgBreak();
            ClearLongFlag(Mcb->Flags, MCB_ZONE_INITED);
            goto errorout;
        }
    }

    ASSERT (IsZoneInited(Mcb));

    /* the caller then looks for the blocks in the index blocks */
    if (!Ext2AreAllBlocksKnown(Vcb, Mcb)) {
        Status = STATUS_UNSUCCESSFUL;
        goto errorout;
    }

    /* delete all data blocks here */
    if (FsRtlNumberOfRunsInLargeMcb(&Mcb->Extents) != 0) {
        for (i = 0; FsRtlGetNextLargeMcbEntry(&Mcb->Extents, i, &Vba, &Lba, &Length); i++) {
            /* ignore the non-existing runs */
            if (-1 == Lba || Vba == 0 || Length <= 0)
                continue;
            /* now do data block free */
            Ext2FreeBlock(IrpContext, Vcb, (ULONG)(Lba - 1), (ULONG)Length);
        }
    }

    /* delete all meta blocks here */
    if (FsRtlNumberOfRunsInLargeMcb(&Mcb->MetaExts) != 0) {
        for (i = 0; FsRtlGetNextLargeMcbEntry(&Mcb->MetaExts, i, &Vba, &Lba, &Length); i++) {
            /* ignore the non-existing runs */
            if (-1 == Lba || Vba == 0 || Length <= 0)
                continue;
            /* now do meta block free */
            Ext2FreeBlock(IrpContext, Vcb, (ULONG)(Lba - 1), (ULONG)Length);
        }
    }

    /* clear data and meta extents */
    Ext2ClearAllExtents(&Mcb->Extents);
    Ext2ClearAllExtents(&Mcb->MetaExts);
    ClearFlag(Mcb->Flags, MCB_ZONE_INITED);

    /* clear inode blocks & sizes, but count the block of the extended attributes */
    Mcb->Inode.i_blocks = Mcb->Inode.i_file_acl ? (BLOCK_SIZE >> 9) : 0;
    Mcb->Inode.i_size = 0;
    memset(&Mcb->Inode.i_block[0], 0, sizeof(__u32) * 15);

    /* the caller will do inode save */

errorout:

    return Status;
}

static NTSTATUS
Ext2TruncateIndirectLocked(
    PEXT2_IRP_CONTEXT IrpContext,
    PEXT2_VCB         Vcb,
    PEXT2_MCB         Mcb,
    PLARGE_INTEGER    Size
)
{
    NTSTATUS Status = STATUS_SUCCESS;

    ULONG    Layer = 0;

    ULONG    Extra = 0;
    ULONG    Wanted = 0;
    ULONG    End;
    ULONG    Base;

    ULONG    SizeArray = 0;
    PULONG   BlockArray = NULL;

    /* translate file size to block */
    End = Base = Vcb->max_data_blocks;
    Wanted = (ULONG)((Size->QuadPart + BLOCK_SIZE - 1) >> BLOCK_BITS);

    /* do fast deletion here */
    if (Wanted == 0) {
        Status = Ext2TruncateIndirectFast(IrpContext, Vcb, Mcb);
        if (NT_SUCCESS(Status))
            goto errorout;
    }

    /* calculate blocks to be freed */
    Extra = End - Wanted;

    for (Layer = EXT2_BLOCK_TYPES; Layer > 0 && Extra; Layer--) {

        if (Vcb->max_blocks_per_layer[Layer - 1] == 0) {
            continue;
        }

        Base -= Vcb->max_blocks_per_layer[Layer - 1];

        if (Layer - 1 == 0) {
            BlockArray = &Mcb->Inode.i_block[0];
            SizeArray = End;
            ASSERT(End == EXT2_NDIR_BLOCKS && Base == 0);
        } else {
            BlockArray = &Mcb->Inode.i_block[EXT2_NDIR_BLOCKS - 1 + Layer - 1];
            SizeArray = 1;
        }

        Status = Ext2TruncateBlock(
                     IrpContext,
                     Vcb,
                     Mcb,
                     Base,
                     End - Base - 1,
                     Layer - 1,
                     SizeArray,
                     BlockArray,
                     &Extra
                 );
        if (!NT_SUCCESS(Status)) {
            break;
        }

        End = Base;
    }

errorout:

    if (!NT_SUCCESS(Status)) {
        Size->QuadPart += ((ULONGLONG)Extra << BLOCK_BITS);
    }

    /* save inode */
    if (Mcb->Inode.i_size > (loff_t)(Size->QuadPart))
        Mcb->Inode.i_size = (loff_t)(Size->QuadPart);
    Ext2SaveInode(IrpContext, Vcb, &Mcb->Inode);

    return Status;
}

/*
 * The index blocks are pinned without a buffer head while they are walked, so
 * keep Ext2FlushVcb away.
 */

NTSTATUS
Ext2MapIndirect(
    IN PEXT2_IRP_CONTEXT    IrpContext,
    IN PEXT2_VCB            Vcb,
    IN PEXT2_MCB            Mcb,
    IN ULONG                Index,
    IN BOOLEAN              bAlloc,
    OUT PULONG              pBlock,
    OUT PULONG              Number
)
{
    NTSTATUS Status;

    ExAcquireResourceSharedLite(&Vcb->BhPinLock, TRUE);
    __try {
        Status = Ext2MapIndirectLocked(IrpContext, Vcb, Mcb,
                                       Index, bAlloc, pBlock, Number);
    } __finally {
        ExReleaseResourceLite(&Vcb->BhPinLock);
    }

    return Status;
}

NTSTATUS
Ext2ExpandIndirect(
    PEXT2_IRP_CONTEXT IrpContext,
    PEXT2_VCB         Vcb,
    PEXT2_MCB         Mcb,
    ULONG             Start,
    ULONG             End,
    PLARGE_INTEGER    Size
)
{
    NTSTATUS Status;

    ExAcquireResourceSharedLite(&Vcb->BhPinLock, TRUE);
    __try {
        Status = Ext2ExpandIndirectLocked(IrpContext, Vcb, Mcb,
                                          Start, End, Size);
    } __finally {
        ExReleaseResourceLite(&Vcb->BhPinLock);
    }

    return Status;
}

NTSTATUS
Ext2TruncateIndirect(
    PEXT2_IRP_CONTEXT IrpContext,
    PEXT2_VCB         Vcb,
    PEXT2_MCB         Mcb,
    PLARGE_INTEGER    Size
)
{
    NTSTATUS Status;

    ExAcquireResourceSharedLite(&Vcb->BhPinLock, TRUE);
    __try {
        Status = Ext2TruncateIndirectLocked(IrpContext, Vcb, Mcb,
                                            Size);
    } __finally {
        ExReleaseResourceLite(&Vcb->BhPinLock);
    }

    return Status;
}
