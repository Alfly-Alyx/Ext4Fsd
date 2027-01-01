/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for Windows >= NT
 * FILE:             resize.c
 * PURPOSE:          Disk Management and diskpart: extend and shrink a volume
 *
 * These programs only change the size of volumes whose file system is named
 * NTFS. The service vds, which does the work for both, asks for that name, and
 * so does the service defragsvc, which it starts to make a volume smaller. Only
 * they get the name, and only for a volume whose size can be changed.
 *
 * Extend: vds changes the partition and sends FSCTL_EXTEND_VOLUME. Shrink:
 * defragsvc reads the bitmap to find out how small the volume can be, sends
 * FSCTL_SHRINK_VOLUME (prepare), moves the files that are behind the new end
 * and sends FSCTL_SHRINK_VOLUME (commit). The partition is changed at the end.
 *
 * The file system is changed by e2fsck.exe and resize2fs.exe. A driver can't
 * start them, so the service Ext2Srv waits in IOCTL_APP_RESIZE for such a
 * request. Also the files are moved by resize2fs, therefore the bitmap shows
 * defragsvc a volume with all its free space at the end.
 */

/* INCLUDES *****************************************************************/

#ifndef EXT2_RESIZE_TEST
#include "ext2fs.h"
#include <ntddvol.h>

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

NTKERNELAPI
PCHAR
PsGetProcessImageFileName (
    IN PEPROCESS Process
);

#ifndef FSCTL_EXTEND_VOLUME
#define FSCTL_EXTEND_VOLUME \
CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 60, METHOD_BUFFERED, FILE_ANY_ACCESS)
#endif

#define EXT2_TOOL_NONE      0
#define EXT2_TOOL_VDS       1
#define EXT2_TOOL_DEFRAG    2

/* how long defragsvc gets the answers for vds after the last request of them */
#define EXT2_TOOL_TIME      (120 * 10000000LL)

/* how often a waiting thread looks if its request was cancelled */
#define EXT2_RESIZE_POLL    (-500 * 10000LL)

#define EXT2_RESIZE_SECTOR  4096

/* one request at a time, for all volumes */
static struct {
    KSPIN_LOCK      Lock;
    KEVENT          Wanted;         /* there is a request for Ext2Srv */
    KEVENT          Done;           /* and Ext2Srv has finished it */
    PFILE_OBJECT    Service;        /* the handle of Ext2Srv */
    PDEVICE_OBJECT  Device;         /* the volume of the request, NULL: none */
    PDEVICE_OBJECT  Smaller;        /* its file system is now smaller */
    ULONGLONG       Size;           /* in bytes, 0: the size of the volume */
    ULONG           Id;
    ULONG           Tool;           /* the process that changes the volume */
    BOOLEAN         Taken;          /* Ext2Srv knows it */
    BOOLEAN         Abandoned;      /* nobody waits for the result any more */
    NTSTATUS        Result;
} Ext2Resize;

/* DEFINITIONS *************************************************************/

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, Ext2ResizeInitialize)
#pragma alloc_text(PAGE, Ext2ResizeNtfsName)
#pragma alloc_text(PAGE, Ext2ResizeFsControl)
#pragma alloc_text(PAGE, Ext2ResizeRefusesTrim)
#endif

/* FUNCTIONS ***************************************************************/

#endif /* EXT2_RESIZE_TEST */

/*
 * The smallest size that resize2fs accepts, in blocks. This is what
 * calculate_minimum_resize_size of resize2fs does.
 */

typedef struct _EXT2_LAYOUT {
    ULONGLONG   Blocks;
    ULONG       Groups;
    ULONG       FirstBlock;
    ULONG       BlocksPerGroup;
    ULONG       InodesPerGroup;
    ULONG       TablePerGroup;      /* blocks of the inodes of a group */
    ULONG       DescPerBlock;
    ULONG       ReservedDesc;
    ULONG       FirstMetaGroup;
    ULONG       GroupsPerFlex;      /* 0: no flex_bg */
    ULONG       Backups[2];         /* of sparse_super2 */
    BOOLEAN     Meta;
    BOOLEAN     Sparse;
    BOOLEAN     Sparse2;
    ULONG       PerExtentBlock;     /* extents in a block, 0: no extents */

    /* free blocks, free inodes and the table of the inodes of a group */
    BOOLEAN   (*Group)(struct _EXT2_LAYOUT *Layout, ULONG Group,
                       PULONG Blocks, PULONG Inodes, PULONGLONG Table);
    PVOID       Context;
} EXT2_LAYOUT, *PEXT2_LAYOUT;

static BOOLEAN
Ext2IsPowerOf(ULONG Number, ULONG Base)
{
    while (Number > Base && Number % Base == 0) {
        Number /= Base;
    }
    return Number == Base;
}

static BOOLEAN
Ext2GroupHasSuper(PEXT2_LAYOUT Layout, ULONG Group)
{
    if (Group == 0) {
        return TRUE;
    }
    if (Layout->Sparse2) {
        return Group == Layout->Backups[0] || Group == Layout->Backups[1];
    }
    return Group == 1 || !Layout->Sparse || Ext2IsPowerOf(Group, 3) ||
           Ext2IsPowerOf(Group, 5) || Ext2IsPowerOf(Group, 7);
}

/* the blocks of a group that never have data */
static ULONG
Ext2GroupOverhead(PEXT2_LAYOUT Layout, ULONG Group, ULONG DescBlocks)
{
    ULONG   Overhead = Layout->TablePerGroup + 2, Index;
    BOOLEAN Super = Ext2GroupHasSuper(Layout, Group);

    if (Super) {
        Overhead++;
    }
    if (!Layout->Meta || Group / Layout->DescPerBlock < Layout->FirstMetaGroup) {
        if (Super) {
            Overhead += DescBlocks;
        }
    } else {
        Index = Group % Layout->DescPerBlock;
        if (Index == 0 || Index == 1 || Index == Layout->DescPerBlock - 1) {
            Overhead++;
        }
    }
    return Overhead;
}

static ULONGLONG
Ext2MinimumBlocks(PEXT2_LAYOUT Layout)
{
    ULONGLONG   Data = Layout->Blocks, Used = 0, Space, Before = 0, Needed, Table;
    ULONGLONG   PerGroup = Layout->BlocksPerGroup;
    ULONG       Groups, Flex, Group, Extra, Overhead, DescBlocks;
    ULONG       FreeBlocks, FreeInodes;

    if (Layout->Meta) {
        DescBlocks = Layout->FirstMetaGroup;
    } else {
        DescBlocks = (Layout->Groups + Layout->DescPerBlock - 1) /
                     Layout->DescPerBlock + Layout->ReservedDesc;
    }

    for (Group = 0; Group < Layout->Groups; Group++) {
        if (!Layout->Group(Layout, Group, &FreeBlocks, &FreeInodes, &Table) ||
            FreeInodes > Layout->InodesPerGroup) {
            return Layout->Blocks;
        }
        Needed = min(FreeBlocks, Layout->BlocksPerGroup) +
                 (ULONGLONG)Ext2GroupOverhead(Layout, Group, DescBlocks);
        if (Data < Needed) {
            return Layout->Blocks;
        }
        Data -= Needed;
        Used += Layout->InodesPerGroup - FreeInodes;
    }

    /* the groups that the inodes need */
    Groups = (ULONG)((Used + Layout->InodesPerGroup - 1) / Layout->InodesPerGroup);
    if (Groups == 0) {
        Groups = 1;
    }
    Flex = Groups;
    if (Layout->GroupsPerFlex) {
        Flex += Layout->GroupsPerFlex - (Groups & (Layout->GroupsPerFlex - 1));
        Flex = min(Flex, Layout->Groups);
    }

    /* and the space for data in them */
    Space = Groups * PerGroup;
    for (Group = 0; Group < Flex; Group++) {
        Overhead = Ext2GroupOverhead(Layout, Group, DescBlocks);
        if (Group < Groups - 1) {
            Before += PerGroup - Overhead;
        }
        Space = Space > Overhead ? Space - Overhead : 0;
    }

    /* more groups for the data */
    while (Data > Space) {
        Extra = (ULONG)((Data - Space + PerGroup - 1) / PerGroup);
        Space += Extra * PerGroup;
        Before += PerGroup - Ext2GroupOverhead(Layout, Groups - 1, DescBlocks);

        Group = Flex;
        Groups += Extra;
        if (Groups > Layout->Groups) {
            return Layout->Blocks;
        }
        if (!Layout->GroupsPerFlex) {
            Flex = Groups;
        } else if (Groups > Flex) {
            Flex = Groups + Layout->GroupsPerFlex -
                   (Groups & (Layout->GroupsPerFlex - 1));
            Flex = min(Flex, Layout->Groups);
        }
        for (; Group < Flex; Group++) {
            Overhead = Ext2GroupOverhead(Layout, Group, DescBlocks);
            if (Group < Groups - 1) {
                Before += PerGroup - Overhead;
            }
            Space = Space > Overhead ? Space - Overhead : 0;
        }
    }

    /* the last group is as big as it must be */
    Needed = 0;
    Group = Groups - 1;
    if (Layout->GroupsPerFlex && (Group & ~(Layout->GroupsPerFlex - 1)) == 0) {
        Group = 0;
    }
    for (; Group < Flex; Group++) {
        Needed += Ext2GroupOverhead(Layout, Group, DescBlocks);
    }
    if (Before < Data) {
        Needed += max(Data - Before, 50);
    } else {
        Needed += 50;
    }
    Needed += Layout->FirstBlock + (Groups - 1) * PerGroup;

    if (!Layout->Group(Layout, Groups - 1, &FreeBlocks, &FreeInodes, &Table)) {
        return Layout->Blocks;
    }
    Needed = max(Needed, Table + Layout->TablePerGroup);
    if (Needed >= Layout->Blocks) {
        return Layout->Blocks;
    }

    /* moved files can need more blocks for their extents */
    if (Layout->PerExtentBlock) {
        Space = (Data + Layout->PerExtentBlock - 1) / Layout->PerExtentBlock;
        Space = max(Space, Used);
        Needed += min(Space, (Layout->Blocks - Needed) / 500);
    }
    return Needed;
}

#ifndef EXT2_RESIZE_TEST

static BOOLEAN
Ext2ReadGroup(PEXT2_LAYOUT Layout, ULONG Group, PULONG Blocks, PULONG Inodes,
              PULONGLONG Table)
{
    PEXT2_VCB               Vcb = Layout->Context;
    struct buffer_head     *Bh = NULL;
    struct ext4_group_desc *Gd = ext4_get_group_desc(&Vcb->sb, Group, &Bh);

    if (!Gd) {
        return FALSE;
    }
    *Blocks = ext4_free_blks_count(&Vcb->sb, Gd);
    *Inodes = ext4_free_inodes_count(&Vcb->sb, Gd);
    *Table = ext4_inode_table(&Vcb->sb, Gd);
    if (Bh) {
        fini_bh(&Bh);
    }
    return TRUE;
}

/*
 * The end of the used blocks that defragsvc is told. A little more than the
 * minimum, that is only an estimation.
 */
static ULONGLONG
Ext2ResizeMinimum(PEXT2_VCB Vcb)
{
    PEXT2_SUPER_BLOCK   Sb = SUPER_BLOCK;
    EXT2_LAYOUT         Layout;
    ULONGLONG           Blocks;

    RtlZeroMemory(&Layout, sizeof(Layout));
    Layout.Context = Vcb;
    Layout.Group = Ext2ReadGroup;
    Layout.Blocks = TOTAL_BLOCKS;
    Layout.Groups = (ULONG)Vcb->sbi.s_groups_count;
    Layout.FirstBlock = Sb->s_first_data_block;
    Layout.BlocksPerGroup = Sb->s_blocks_per_group;
    Layout.InodesPerGroup = Sb->s_inodes_per_group;
    Layout.TablePerGroup = (Sb->s_inodes_per_group * Vcb->InodeSize +
                            BLOCK_SIZE - 1) / BLOCK_SIZE;
    Layout.DescPerBlock = (ULONG)Vcb->sbi.s_desc_per_block;
    if (IsFlagOn(Sb->s_feature_compat, EXT4_FEATURE_COMPAT_RESIZE_INODE)) {
        Layout.ReservedDesc = Sb->s_reserved_gdt_blocks;
    }
    Layout.Meta = BooleanFlagOn(Sb->s_feature_incompat, EXT4_FEATURE_INCOMPAT_META_BG);
    Layout.FirstMetaGroup = Sb->s_first_meta_bg;
    Layout.Sparse = BooleanFlagOn(Sb->s_feature_ro_compat, EXT4_FEATURE_RO_COMPAT_SPARSE_SUPER);
    Layout.Sparse2 = BooleanFlagOn(Sb->s_feature_compat, EXT4_FEATURE_COMPAT_SPARSE_SUPER2);
    if (IsFlagOn(Sb->s_feature_incompat, EXT4_FEATURE_INCOMPAT_EXTENTS)) {
        Layout.PerExtentBlock = BLOCK_SIZE / 12 - 1;
    }
    Layout.Backups[0] = Sb->s_backup_bgs[0];
    Layout.Backups[1] = Sb->s_backup_bgs[1];
    if (IsFlagOn(Sb->s_feature_incompat, EXT4_FEATURE_INCOMPAT_FLEX_BG) &&
        Sb->s_log_groups_per_flex < 32) {
        Layout.GroupsPerFlex = 1U << Sb->s_log_groups_per_flex;
    }
    if (!Layout.BlocksPerGroup || !Layout.InodesPerGroup || !Layout.DescPerBlock) {
        return Layout.Blocks;
    }

    Blocks = Ext2MinimumBlocks(&Layout);
    Blocks += Blocks / 64 + 1024 * 1024 / BLOCK_SIZE;
    return min(Blocks, Layout.Blocks);
}

VOID
Ext2ResizeInitialize(VOID)
{
    KeInitializeSpinLock(&Ext2Resize.Lock);
    KeInitializeEvent(&Ext2Resize.Wanted, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Ext2Resize.Done, NotificationEvent, FALSE);
}

/*
 * Who asks
 */

/* S-1-5-80 and the SHA-1 of "DEFRAGSVC", as "sc showsid defragsvc" prints it.
   ntoskrnl.lib has no RtlCreateServiceSid. */
static const struct {
    UCHAR                       Revision;
    UCHAR                       SubAuthorityCount;
    SID_IDENTIFIER_AUTHORITY    IdentifierAuthority;
    ULONG                       SubAuthority[6];
} Ext2DefragSid = {
    SID_REVISION, 6, SECURITY_NT_AUTHORITY,
    {80, 654447679, 1163530548, 981569129, 3608673666, 3128964045}
};

/* is the service defragsvc in the token of the process? */
static BOOLEAN
Ext2IsDefragService(PEPROCESS Process)
{
    PACCESS_TOKEN   Token;
    PTOKEN_GROUPS   Groups = NULL;
    BOOLEAN         Found = FALSE;
    ULONG           i;

    Token = PsReferencePrimaryToken(Process);
    if (NT_SUCCESS(SeQueryInformationToken(Token, TokenGroups, (PVOID *)&Groups))) {
        for (i = 0; i < Groups->GroupCount && !Found; i++) {
            Found = RtlEqualSid(Groups->Groups[i].Sid, (PSID)&Ext2DefragSid);
        }
        ExFreePool(Groups);
    }
    PsDereferencePrimaryToken(Token);
    return Found;
}

static ULONG
Ext2GetDiskTool(PIRP Irp)
{
    PEPROCESS   Process;
    PCHAR       Name;

    if (Irp->RequestorMode == KernelMode) {
        return EXT2_TOOL_NONE;
    }
    Process = IoGetRequestorProcess(Irp);
    Name = Process ? PsGetProcessImageFileName(Process) : NULL;
    if (Name == NULL) {
        return EXT2_TOOL_NONE;
    }
    if (_stricmp(Name, "vds.exe") == 0) {
        return EXT2_TOOL_VDS;
    }
    if (_stricmp(Name, "svchost.exe") == 0 &&
        Ext2IsDefragService(Process)) {
        return EXT2_TOOL_DEFRAG;
    }
    return EXT2_TOOL_NONE;
}

static BOOLEAN
Ext2IsAdministrator(PIRP Irp)
{
    PEPROCESS       Process = IoGetRequestorProcess(Irp);
    PACCESS_TOKEN   Token;
    BOOLEAN         Admin;

    if (Irp->RequestorMode == KernelMode) {
        return TRUE;
    }
    if (!Process) {
        return FALSE;
    }
    Token = PsReferencePrimaryToken(Process);
    Admin = SeTokenIsAdmin(Token);
    PsDereferencePrimaryToken(Token);
    return Admin;
}

/*
 * Is the volume in BitLocker? That can only be seen on the disk, below it. Its
 * keys are at fixed places of the partition, that resize2fs doesn't keep free.
 * Also TRUE if it can't be found out.
 */
static BOOLEAN
Ext2IsInBitLocker(PEXT2_VCB Vcb)
{
    static const UCHAR Guid[2][16] = {
        { 0x3B, 0xD6, 0x67, 0x49, 0x29, 0x2E, 0xD8, 0x4A,
          0x83, 0x99, 0xF6, 0xA3, 0x39, 0xE3, 0xD0, 0x01 },
        { 0x3B, 0x4D, 0xA8, 0x92, 0x80, 0xDD, 0x0E, 0x4D,
          0x9E, 0x4E, 0xB1, 0xE3, 0x28, 0x4E, 0xAE, 0xD8 }
    };
    VOLUME_DISK_EXTENTS Extents;
    ULONG               Size = sizeof(Extents), i;
    WCHAR               Name[48];
    UNICODE_STRING      Path;
    PFILE_OBJECT        FileObject = NULL;
    PDEVICE_OBJECT      Disk = NULL;
    IO_STATUS_BLOCK     IoStatus;
    KEVENT              Event;
    PUCHAR              Buffer;
    PIRP                Irp;
    NTSTATUS            Status;
    BOOLEAN             Found = TRUE;

    /* only a volume that is one partition */
    Status = Ext2DiskIoControl(Vcb->TargetDeviceObject,
                               IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                               NULL, 0, &Extents, &Size);
    if (!NT_SUCCESS(Status) || Extents.NumberOfDiskExtents != 1) {
        return TRUE;
    }
    if (_snwprintf(Name, 48, L"\\Device\\Harddisk%u\\Partition0",
                   Extents.Extents[0].DiskNumber) < 0) {
        return TRUE;
    }
    Name[47] = 0;
    RtlInitUnicodeString(&Path, Name);
    if (!NT_SUCCESS(IoGetDeviceObjectPointer(&Path, FILE_READ_ATTRIBUTES,
                                             &FileObject, &Disk))) {
        return TRUE;
    }
    Buffer = Ext2AllocatePool(NonPagedPool, EXT2_RESIZE_SECTOR, 'zRxE');
    if (!Buffer) {
        ObDereferenceObject(FileObject);
        return TRUE;
    }

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_READ, Disk, Buffer,
                                       EXT2_RESIZE_SECTOR,
                                       &Extents.Extents[0].StartingOffset,
                                       &Event, &IoStatus);
    if (Irp) {
        SetFlag(IoGetNextIrpStackLocation(Irp)->Flags, SL_OVERRIDE_VERIFY_VOLUME);
        Status = IoCallDriver(Disk, Irp);
        if (Status == STATUS_PENDING) {
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = IoStatus.Status;
        }
        if (NT_SUCCESS(Status) && IoStatus.Information == EXT2_RESIZE_SECTOR) {
            Found = RtlEqualMemory(Buffer + 3, "-FVE-FS-", 8);
            for (i = 0; i < 2; i++) {
                if (RtlEqualMemory(Buffer + 160, Guid[i], 16) ||
                    RtlEqualMemory(Buffer + 424, Guid[i], 16)) {
                    Found = TRUE;
                }
            }
        }
    }

    Ext2FreePool(Buffer, 'zRxE');
    ObDereferenceObject(FileObject);
    return Found;
}

/*
 * Does this program get the name NTFS, and the answers of NTFS that belong to
 * it? If not, Windows refuses before it touches the partition.
 */
BOOLEAN
Ext2ResizeNtfsName(PIRP Irp, PEXT2_VCB Vcb)
{
    LARGE_INTEGER   Now;
    ULONG           Tool = Ext2GetDiskTool(Irp);

    PAGED_CODE();

    if (Tool == EXT2_TOOL_NONE || Ext2Resize.Service == NULL) {
        return FALSE;
    }
    /* an unlocked LUKS volume or a logical volume isn't the partition */
    if (Vcb->Luks || IsVcbReadOnly(Vcb) || !IsMounted(Vcb) ||
        IsFlagOn(Vcb->Flags, VCB_NEEDS_REPAIR) ||
        IsFlagOn(Vcb->Flags, VCB_FLOPPY_DISK)) {
        return FALSE;
    }

    /* defragsvc also has its own work, that isn't for this volume */
    KeQuerySystemTime(&Now);
    if (Tool == EXT2_TOOL_DEFRAG &&
        (Now.QuadPart < Vcb->ToolTime.QuadPart ||
         Now.QuadPart - Vcb->ToolTime.QuadPart > EXT2_TOOL_TIME)) {
        return FALSE;
    }
    if (Ext2IsInBitLocker(Vcb)) {
        return FALSE;
    }
    Vcb->ToolTime = Now;
    return TRUE;
}

/*
 * defragsvc gets a bitmap that isn't the one of the disk, so the blocks that
 * are free in it must never be trimmed.
 */
BOOLEAN
Ext2ResizeRefusesTrim(PIRP Irp, ULONG IoControlCode)
{
    PAGED_CODE();

    return IoControlCode == IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES &&
           Ext2GetDiskTool(Irp) == EXT2_TOOL_DEFRAG;
}

/*
 * The requests, and Ext2Srv
 */

/* may this process lock the volume, although Windows has handles of it? */
BOOLEAN
Ext2IsResizeTool(PEXT2_VCB Vcb)
{
    KIRQL   Irql;
    BOOLEAN Tool;

    KeAcquireSpinLock(&Ext2Resize.Lock, &Irql);
    Tool = Ext2Resize.Device != NULL && Ext2Resize.Device == Vcb->RealDevice &&
           Ext2Resize.Tool != 0 &&
           Ext2Resize.Tool == HandleToULong(PsGetCurrentProcessId());
    KeReleaseSpinLock(&Ext2Resize.Lock, Irql);

    return Tool;
}

/* wait as long as somebody is interested in it */
static NTSTATUS
Ext2ResizeWait(PIRP Irp, PKEVENT Event)
{
    LARGE_INTEGER   Poll;
    NTSTATUS        Status;

    do {
        Poll.QuadPart = EXT2_RESIZE_POLL;
        Status = KeWaitForSingleObject(Event, Executive, UserMode, FALSE, &Poll);
    } while (Status == STATUS_TIMEOUT && !Irp->Cancel);

    return Status == STATUS_SUCCESS ? STATUS_SUCCESS : STATUS_CANCELLED;
}

/* let Ext2Srv change the size of the file system, 0: the size of the volume */
static NTSTATUS
Ext2ResizeVolume(PIRP Irp, PEXT2_VCB Vcb, ULONGLONG Size)
{
    KIRQL       Irql;
    NTSTATUS    Status = STATUS_SUCCESS;

    KeAcquireSpinLock(&Ext2Resize.Lock, &Irql);
    if (Ext2Resize.Service == NULL) {
        Status = STATUS_NOT_SUPPORTED;
    } else if (Ext2Resize.Device) {
        Status = STATUS_DEVICE_BUSY;
    } else {
        ObReferenceObject(Vcb->RealDevice);
        Ext2Resize.Device = Vcb->RealDevice;
        Ext2Resize.Size = Size;
        Ext2Resize.Id++;
        Ext2Resize.Tool = 0;
        Ext2Resize.Taken = FALSE;
        Ext2Resize.Abandoned = FALSE;
        Ext2Resize.Result = STATUS_UNSUCCESSFUL;
        KeClearEvent(&Ext2Resize.Done);
        KeSetEvent(&Ext2Resize.Wanted, 0, FALSE);
    }
    KeReleaseSpinLock(&Ext2Resize.Lock, Irql);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    Status = Ext2ResizeWait(Irp, &Ext2Resize.Done);

    KeAcquireSpinLock(&Ext2Resize.Lock, &Irql);
    if (KeReadStateEvent(&Ext2Resize.Done)) {
        Status = Ext2Resize.Result;
    } else if (Ext2Resize.Taken) {
        /* it can't be stopped in the middle */
        Ext2Resize.Abandoned = TRUE;
        KeReleaseSpinLock(&Ext2Resize.Lock, Irql);
        return STATUS_CANCELLED;
    } else {
        KeClearEvent(&Ext2Resize.Wanted);
    }
    Ext2Resize.Device = NULL;
    KeReleaseSpinLock(&Ext2Resize.Lock, Irql);

    ObDereferenceObject(Vcb->RealDevice);
    return Status;
}

/* the lock is held. Returns the device that isn't used any more */
static PDEVICE_OBJECT
Ext2ResizeFinish(NTSTATUS Result)
{
    PDEVICE_OBJECT  Device = NULL;

    Ext2Resize.Result = Result;
    Ext2Resize.Tool = 0;
    if (NT_SUCCESS(Result)) {
        Ext2Resize.Smaller = Ext2Resize.Size ? Ext2Resize.Device : NULL;
    }
    if (Ext2Resize.Abandoned) {
        Device = Ext2Resize.Device;
        Ext2Resize.Device = NULL;
    } else {
        KeSetEvent(&Ext2Resize.Done, 0, FALSE);
    }
    return Device;
}

/* the handle of Ext2Srv is closed, also if it has crashed */
VOID
Ext2ResizeCleanup(PFILE_OBJECT FileObject)
{
    PDEVICE_OBJECT  Device = NULL;
    KIRQL           Irql;

    KeAcquireSpinLock(&Ext2Resize.Lock, &Irql);
    if (FileObject && Ext2Resize.Service == FileObject) {
        Ext2Resize.Service = NULL;
        if (Ext2Resize.Device && !KeReadStateEvent(&Ext2Resize.Done)) {
            Device = Ext2ResizeFinish(STATUS_UNSUCCESSFUL);
        }
    }
    KeReleaseSpinLock(&Ext2Resize.Lock, Irql);
    if (Device) {
        ObDereferenceObject(Device);
    }
}

/* the next request, and the name of its volume */
static NTSTATUS
Ext2ResizeNext(PIRP Irp, PFILE_OBJECT FileObject, PEXT2_RESIZE_REQUEST Request)
{
    POBJECT_NAME_INFORMATION    Name;
    PDEVICE_OBJECT              Device = NULL;
    KIRQL                       Irql;
    ULONG                       Size = sizeof(*Name) + sizeof(Request->Name);
    NTSTATUS                    Status = STATUS_SUCCESS;

    KeAcquireSpinLock(&Ext2Resize.Lock, &Irql);
    if (Ext2Resize.Service == NULL) {
        Ext2Resize.Service = FileObject;
    } else if (Ext2Resize.Service != FileObject) {
        Status = STATUS_SHARING_VIOLATION;
    }
    KeReleaseSpinLock(&Ext2Resize.Lock, Irql);

    while (NT_SUCCESS(Status) && !Device) {
        Status = Ext2ResizeWait(Irp, &Ext2Resize.Wanted);
        if (NT_SUCCESS(Status)) {
            KeAcquireSpinLock(&Ext2Resize.Lock, &Irql);
            if (Ext2Resize.Device && !Ext2Resize.Taken) {
                Ext2Resize.Taken = TRUE;
                Device = Ext2Resize.Device;
                ObReferenceObject(Device);
                Request->Id = Ext2Resize.Id;
                Request->Size = Ext2Resize.Size;
            }
            KeReleaseSpinLock(&Ext2Resize.Lock, Irql);
        }
    }
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    /* without a name Ext2Srv answers that it has failed */
    RtlZeroMemory(Request->Name, sizeof(Request->Name));
    Name = Ext2AllocatePool(PagedPool, Size, 'zRxE');
    if (Name) {
        if (NT_SUCCESS(ObQueryNameString(Device, Name, Size, &Size)) &&
            Name->Name.Length < sizeof(Request->Name)) {
            RtlCopyMemory(Request->Name, Name->Name.Buffer, Name->Name.Length);
        }
        Ext2FreePool(Name, 'zRxE');
    }
    ObDereferenceObject(Device);
    return STATUS_SUCCESS;
}

NTSTATUS
Ext2ResizeServiceControl(IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIRP                    Irp = IrpContext->Irp;
    PIO_STACK_LOCATION      Sp = IoGetCurrentIrpStackLocation(Irp);
    PEXT2_RESIZE_REQUEST    Request = Irp->AssociatedIrp.SystemBuffer;
    PDEVICE_OBJECT          Device = NULL;
    KIRQL                   Irql;
    NTSTATUS                Status = STATUS_SUCCESS;

    if (!IsExt2FsDevice(IrpContext->DeviceObject) || Request == NULL ||
        Sp->Parameters.DeviceIoControl.InputBufferLength != sizeof(*Request) ||
        Sp->Parameters.DeviceIoControl.OutputBufferLength != sizeof(*Request) ||
        Request->Magic != EXT2_APP_RESIZE_MAGIC) {
        Status = STATUS_INVALID_PARAMETER;
    } else if (!Ext2IsAdministrator(Irp)) {
        Status = STATUS_ACCESS_DENIED;
    } else if (Request->Command == APP_CMD_RESIZE_WAIT) {
        Status = Ext2ResizeNext(Irp, Sp->FileObject, Request);
    } else {
        KeAcquireSpinLock(&Ext2Resize.Lock, &Irql);
        if (Ext2Resize.Service != Sp->FileObject || !Ext2Resize.Taken ||
            Ext2Resize.Device == NULL || Ext2Resize.Id != Request->Id ||
            KeReadStateEvent(&Ext2Resize.Done)) {
            Status = STATUS_INVALID_PARAMETER;
        } else if (Request->Command == APP_CMD_RESIZE_TOOL) {
            Ext2Resize.Tool = Request->Value;
        } else if (Request->Command == APP_CMD_RESIZE_DONE) {
            Device = Ext2ResizeFinish(Request->Value ? STATUS_UNSUCCESSFUL :
                                      STATUS_SUCCESS);
        } else {
            Status = STATUS_INVALID_PARAMETER;
        }
        KeReleaseSpinLock(&Ext2Resize.Lock, Irql);
        if (Device) {
            ObDereferenceObject(Device);
        }
    }

    if (NT_SUCCESS(Status)) {
        Irp->IoStatus.Information = sizeof(*Request);
    }
    Ext2CompleteIrpContext(IrpContext, Status);
    return Status;
}

/*
 * The requests of vds and defragsvc
 */

static NTSTATUS
Ext2ResizeExtend(PIRP Irp, PEXT2_VCB Vcb, ULONG Length)
{
    PLONGLONG   Sectors = Irp->AssociatedIrp.SystemBuffer;

    if (Sectors == NULL || Length < sizeof(*Sectors) || *Sectors < 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if ((ULONGLONG)*Sectors < TOTAL_BLOCKS * (BLOCK_SIZE / SECTOR_SIZE)) {
        return STATUS_INVALID_PARAMETER;
    }
    /* the partition has its new size already */
    return Ext2ResizeVolume(Irp, Vcb, 0);
}

static NTSTATUS
Ext2ResizeShrink(PIRP Irp, PEXT2_VCB Vcb, ULONG Length)
{
    PSHRINK_VOLUME_INFORMATION  Info = Irp->AssociatedIrp.SystemBuffer;
    ULONGLONG                   Size;

    if (Info == NULL || Length < sizeof(*Info)) {
        return STATUS_INVALID_PARAMETER;
    }

    switch (Info->ShrinkRequestType) {

    case ShrinkPrepare:
        Size = (ULONGLONG)Info->NewNumberOfSectors * SECTOR_SIZE;
        InterlockedExchange64(&Vcb->ShrinkSize, 0);
        if (Info->NewNumberOfSectors <= 0 ||
            Size / BLOCK_SIZE > TOTAL_BLOCKS) {
            return STATUS_INVALID_PARAMETER;
        }
        /* resize2fs knows the real minimum, if this one is too careful */
        if (Size / BLOCK_SIZE < TOTAL_BLOCKS -
            ext3_free_blocks_count(SUPER_BLOCK)) {
            return STATUS_DISK_FULL;
        }
        InterlockedExchange64(&Vcb->ShrinkSize, (LONGLONG)(Size - Size % 4096));
        return STATUS_SUCCESS;

    case ShrinkCommit:
        /* NewNumberOfSectors is 0 here, only ShrinkPrepare has the size */
        Size = (ULONGLONG)InterlockedExchange64(&Vcb->ShrinkSize, 0);
        if (Size == 0) {
            return STATUS_INVALID_PARAMETER;
        }
        return Ext2ResizeVolume(Irp, Vcb, Size);

    case ShrinkAbort:
        InterlockedExchange64(&Vcb->ShrinkSize, 0);
        /* the partition was not changed after the file system was */
        if (Ext2Resize.Smaller == Vcb->RealDevice) {
            return Ext2ResizeVolume(Irp, Vcb, 0);
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS
Ext2ResizeNtfsData(PIRP Irp, PEXT2_VCB Vcb, ULONG Length)
{
    PNTFS_VOLUME_DATA_BUFFER    Data = Irp->AssociatedIrp.SystemBuffer;

    if (Data == NULL || Length < sizeof(*Data)) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    RtlZeroMemory(Data, sizeof(*Data));
    RtlCopyMemory(&Data->VolumeSerialNumber, SUPER_BLOCK->s_uuid,
                  sizeof(Data->VolumeSerialNumber));
    Data->BytesPerSector = SECTOR_SIZE;
    Data->BytesPerCluster = BLOCK_SIZE;
    Data->TotalClusters.QuadPart = TOTAL_BLOCKS;
    Data->NumberSectors.QuadPart = TOTAL_BLOCKS * (BLOCK_SIZE / SECTOR_SIZE);
    Data->FreeClusters.QuadPart = ext3_free_blocks_count(SUPER_BLOCK);
    Data->BytesPerFileRecordSegment = 1024;
    Data->ClustersPerFileRecordSegment = 1;
    Data->MftValidDataLength.QuadPart = BLOCK_SIZE;
    Data->MftStartLcn.QuadPart = 1;
    Data->Mft2StartLcn.QuadPart = 2;
    Data->MftZoneStart.QuadPart = 1;
    Data->MftZoneEnd.QuadPart = 2;
    Irp->IoStatus.Information = sizeof(*Data);
    return STATUS_SUCCESS;
}

/* all that is used at the begin, resize2fs moves it there */
static NTSTATUS
Ext2ResizeBitmap(PIRP Irp, PEXT2_VCB Vcb, PEXTENDED_IO_STACK_LOCATION Sp)
{
    PVOLUME_BITMAP_BUFFER   Output = Irp->UserBuffer;
    PVOID                   Input = Sp->Parameters.FileSystemControl.Type3InputBuffer;
    ULONG                   Room = Sp->Parameters.FileSystemControl.OutputBufferLength;
    ULONG                   Head = FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer);
    ULONGLONG               Start, Total = TOTAL_BLOCKS, Used, Bytes, i, First;
    NTSTATUS                Status = STATUS_SUCCESS;

    if (Sp->Parameters.FileSystemControl.InputBufferLength <
        sizeof(STARTING_LCN_INPUT_BUFFER) || Room < sizeof(VOLUME_BITMAP_BUFFER)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    Used = Ext2ResizeMinimum(Vcb);
    __try {
        ProbeForRead(Input, sizeof(STARTING_LCN_INPUT_BUFFER), sizeof(UCHAR));
        ProbeForWrite(Output, Room, sizeof(UCHAR));
        Start = (ULONGLONG)((PSTARTING_LCN_INPUT_BUFFER)Input)->StartingLcn.QuadPart;
        if (Start >= Total) {
            return STATUS_INVALID_PARAMETER;
        }
        Start &= ~7ULL;
        Bytes = (Total - Start + 7) / 8;
        if (Bytes > Room - Head) {
            Bytes = Room - Head;
            Status = STATUS_BUFFER_OVERFLOW;
        }
        for (i = 0; i < Bytes; i++) {
            First = Start + i * 8;
            Output->Buffer[i] = (UCHAR)(First + 8 <= Used ? 0xFF :
                                First >= Used ? 0 : (1 << (Used - First)) - 1);
        }
        Output->StartingLcn.QuadPart = (LONGLONG)Start;
        Output->BitmapSize.QuadPart = (LONGLONG)(Total - Start);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return STATUS_INVALID_USER_BUFFER;
    }
    Irp->IoStatus.Information = (ULONG_PTR)(Head + Bytes);
    return Status;
}

/* FALSE: not a request for this file, it still has to be done */
BOOLEAN
Ext2ResizeFsControl(IN PEXT2_IRP_CONTEXT IrpContext, IN ULONG Code,
                    OUT PNTSTATUS Status)
{
    PIRP                        Irp = IrpContext->Irp;
    PEXTENDED_IO_STACK_LOCATION Sp =
        (PEXTENDED_IO_STACK_LOCATION)IoGetCurrentIrpStackLocation(Irp);
    PEXT2_VCB                   Vcb;
    ULONG                       Input = Sp->Parameters.FileSystemControl.InputBufferLength;
    ULONG                       Output = Sp->Parameters.FileSystemControl.OutputBufferLength;

    PAGED_CODE();

    if (IsExt2FsDevice(IrpContext->DeviceObject)) {
        return FALSE;
    }
    Vcb = (PEXT2_VCB)IrpContext->DeviceObject->DeviceExtension;

    switch (Code) {

    case FSCTL_EXTEND_VOLUME:
    case FSCTL_SHRINK_VOLUME:
        /* like all that writes to the disk below the files */
        if (!Ext2IsAdministrator(Irp)) {
            *Status = STATUS_ACCESS_DENIED;
        } else if (IsVcbReadOnly(Vcb)) {
            *Status = STATUS_MEDIA_WRITE_PROTECTED;
        } else if (Vcb->Luks || Ext2IsInBitLocker(Vcb)) {
            *Status = STATUS_NOT_SUPPORTED;
        } else if (Code == FSCTL_EXTEND_VOLUME) {
            *Status = Ext2ResizeExtend(Irp, Vcb, Input);
        } else {
            *Status = Ext2ResizeShrink(Irp, Vcb, Input);
        }
        break;

    case FSCTL_MOVE_FILE:
        if (Ext2GetDiskTool(Irp) == EXT2_TOOL_NONE) {
            return FALSE;
        }
        *Status = STATUS_INVALID_PARAMETER;
        break;

    case FSCTL_GET_NTFS_VOLUME_DATA:
    case FSCTL_GET_VOLUME_BITMAP:
    case FSCTL_GET_COMPRESSION:
        if (!Ext2ResizeNtfsName(Irp, Vcb)) {
            return FALSE;
        }
        if (Code == FSCTL_GET_COMPRESSION) {
            if (Irp->AssociatedIrp.SystemBuffer == NULL || Output < sizeof(USHORT)) {
                *Status = STATUS_INVALID_PARAMETER;
                break;
            }
            *(PUSHORT)Irp->AssociatedIrp.SystemBuffer = COMPRESSION_FORMAT_NONE;
            Irp->IoStatus.Information = sizeof(USHORT);
            *Status = STATUS_SUCCESS;
            break;
        }
        ExAcquireResourceSharedLite(&Vcb->MainResource, TRUE);
        __try {
            *Status = Code == FSCTL_GET_VOLUME_BITMAP ?
                      Ext2ResizeBitmap(Irp, Vcb, Sp) :
                      Ext2ResizeNtfsData(Irp, Vcb, Output);
        } __finally {
            ExReleaseResourceLite(&Vcb->MainResource);
        }
        break;

    default:
        return FALSE;
    }

    Ext2CompleteIrpContext(IrpContext, *Status);
    return TRUE;
}

#endif /* EXT2_RESIZE_TEST */
