/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             luks.c
 * PURPOSE:          Volumes encrypted by Linux (LUKS). The header and the
 *                   passphrase are handled by the program that asks for it: only the
 *                   key of the volume comes here. An unlocked volume has a device
 *                   object of its own, whose sectors are decrypted, that stands
 *                   between the file system and the volume of Windows. If it contains
 *                   logical volumes (LVM), each one that has ext is a volume of
 *                   Windows of its own, as if it was a partition.
 *                   The keys are only kept in nonpaged memory, they are not written on
 *                   a disk, in the registry or in the debug output. What is written to
 *                   the volume is encrypted in other memory than the one of the file
 *                   system, and never goes outside of the data: the header stays as is.
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"
#include "ext2crypt.h"
#include <mountmgr.h>
#include <mountdev.h>
#include <ntddvol.h>
#include <initguid.h>
#include <wdmguid.h>

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

#define EXT2_LUKS_TAG           'KL2E'
#define EXT2_LUKS_CHUNK         (64 * 1024)
#define EXT2_LUKS_WRITE         (256 * 1024)            /* written at once by a thread */
#define EXT2_LUKS_THREADS       4
#define EXT2_LUKS_HEADER        512
#define EXT2_LUKS_MAX_READ      (1024 * 1024)
#define EXT2_LUKS_MAX_HEADER    (144 * 1024 * 1024)     /* the largest of cryptsetup */

/* the keys of a thread, that can't be shared */
typedef struct _EXT2_LUKS_THREAD {
    PEXT2_LUKS_DEVICE   Luks;
    PVOID               Thread;
    PULONGLONG          Mask;           /* EXT2_LUKS_CHUNK bytes */
    PUCHAR              Buffer;         /* EXT2_LUKS_WRITE bytes, and what it needs to be */
    PMDL                Mdl;            /* written: nothing is allocated when memory is */
    PIRP                Irp;            /* written to free it */
    KEVENT              Done;
    EXT2_AES_KEY        Data;
    EXT2_AES_KEY        Tweak;
} EXT2_LUKS_THREAD, *PEXT2_LUKS_THREAD;

/* extension of the device object of an unlocked volume */
struct _EXT2_LUKS_DEVICE {
    EXT2_IDENTIFIER     Identifier;     /* first, as in EXT2_VCB */
    LIST_ENTRY          Link;           /* of Ext2LuksList, while it is unlocked */
    LONG                References;     /* that list, and each mounted volume */
    BOOLEAN             Linked;
    BOOLEAN             Mounted;        /* it was by this driver, at least once */
    BOOLEAN             Closed;         /* the key was erased */
    BOOLEAN             Letter;         /* had none before it was unlocked */
    BOOLEAN             Writable;
    BOOLEAN             Discard;        /* its header allows TRIM */
    LIST_ENTRY          Volumes;        /* EXT2_LV_DEVICE, or empty: it contains ext */
    LONG                Resets;         /* times that the disk asked to verify them */
    BOOLEAN             Removable;      /* its media can be changed */
    BOOLEAN             Changed;        /* another one is there: nothing is written */
    ULONG               Changes;        /* count of the disk when it was unlocked */
    PFILE_OBJECT        File;           /* of the volume, to know when it is removed */
    PVOID               Notification;
    ULONG               Volume;         /* N of \Device\HarddiskVolumeN */
    PDEVICE_OBJECT      Device;
    PDEVICE_OBJECT      LowerDevice;    /* where the requests are sent */
    PDEVICE_OBJECT      RealDevice;     /* the volume, as in its VPB */
    ULONGLONG           Offset;         /* of the data in the volume */
    ULONGLONG           Size;
    ULONGLONG           Tweak;
    ULONG               SectorSize;
    UCHAR               Header[EXT2_LUKS_HEADER];

    EX_RUNDOWN_REF      KeyUse;
    KSPIN_LOCK          Lock;
    LIST_ENTRY          Queue;          /* of IRP */
    KSEMAPHORE          Ready;
    ULONG               Threads;
    EXT2_LUKS_THREAD    Thread[EXT2_LUKS_THREADS];
};

/* extension of the device object of a logical volume */
typedef struct _EXT2_LV_DEVICE {
    EXT2_IDENTIFIER     Identifier;     /* first, as in EXT2_VCB */
    LIST_ENTRY          Link;           /* of Luks->Volumes */
    PEXT2_LUKS_DEVICE   Luks;           /* with a reference */
    PDEVICE_OBJECT      Device;
    ULONG               Number;         /* N of \Device\Ext2LuksVolumeN */
    HANDLE              Handle;         /* while it is being removed */
    BOOLEAN             Writable;
    LONG                Resets;         /* of Luks, that this volume knows */
    EX_RUNDOWN_REF      Use;            /* requests in progress */
    CHAR                Id[32];
    ULONGLONG           Size;
    DISK_GEOMETRY       Geometry;
    ULONG               Count;
    PEXT2_LUKS_SEGMENT  Segment;
} EXT2_LV_DEVICE, *PEXT2_LV_DEVICE;

/* a request on several segments */
typedef struct _EXT2_LV_WORK {
    WORK_QUEUE_ITEM     Item;
    PEXT2_LV_DEVICE     Volume;
    PIRP                Irp;
} EXT2_LV_WORK, *PEXT2_LV_WORK;

#define EXT2_LV_TRIM_RANGES     64

typedef struct _EXT2_LV_TRIM {
    DEVICE_MANAGE_DATA_SET_ATTRIBUTES   Attributes;
    DEVICE_DATA_SET_RANGE               Ranges[EXT2_LV_TRIM_RANGES];
} EXT2_LV_TRIM, *PEXT2_LV_TRIM;

/* the disk is removed */
typedef struct _EXT2_LUKS_REMOVAL {
    WORK_QUEUE_ITEM     Item;
    PEXT2_LUKS_DEVICE   Luks;
    PKEVENT             Done;           /* NULL if nobody waits for it, and for the status */
    PNTSTATUS           Status;
} EXT2_LUKS_REMOVAL, *PEXT2_LUKS_REMOVAL;

typedef struct _EXT2_LUKS_WORK {
    WORK_QUEUE_ITEM     Item;
    KEVENT              Done;
    PEXT2_LUKS          Request;
    PUCHAR              Data;
    ULONG               DataSize;       /* room for what is returned */
    ULONG               InSize;         /* what was given */
    ULONG               Returned;
    NTSTATUS            Status;
} EXT2_LUKS_WORK, *PEXT2_LUKS_WORK;

static LIST_ENTRY       Ext2LuksList;
static KSPIN_LOCK       Ext2LuksLock;
static KEVENT           Ext2LuksCommand;        /* one at a time */
static LONG             Ext2LuksNumber;         /* of the last logical volume */

/* DEFINITIONS *************************************************************/

VOID
Ext2LuksInitialize(VOID)
{
    InitializeListHead(&Ext2LuksList);
    KeInitializeSpinLock(&Ext2LuksLock);
    KeInitializeEvent(&Ext2LuksCommand, SynchronizationEvent, TRUE);
}

BOOLEAN
Ext2IsLuksDevice(PDEVICE_OBJECT DeviceObject)
{
    PEXT2_LUKS_DEVICE Luks = DeviceObject->DeviceExtension;

    return !IsExt2FsDevice(DeviceObject) && Luks &&
           (Luks->Identifier.Type == EXT2LUK || Luks->Identifier.Type == EXT2LVD);
}

/* requests to a device ******************************************************/

static NTSTATUS
Ext2LuksWaitIrp(PDEVICE_OBJECT Device, PIRP Irp, PKEVENT Event, PIO_STATUS_BLOCK IoStatus)
{
    NTSTATUS Status = IoCallDriver(Device, Irp);

    if (Status == STATUS_PENDING) {
        KeWaitForSingleObject(Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus->Status;
    }
    return Status;
}

/* the buffer is in nonpaged memory */
static NTSTATUS
Ext2LuksTransfer(ULONG Major, PDEVICE_OBJECT Device, ULONGLONG Offset, PVOID Buffer, ULONG Size,
                 UCHAR Flags)
{
    IO_STATUS_BLOCK IoStatus = { 0 };
    LARGE_INTEGER   Start;
    KEVENT          Event;
    PIRP            Irp;
    NTSTATUS        Status;

    Start.QuadPart = (LONGLONG)Offset;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(Major, Device, Buffer, Size, &Start, &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    IoGetNextIrpStackLocation(Irp)->Flags |= Flags;

    Status = Ext2LuksWaitIrp(Device, Irp, &Event, &IoStatus);
    if (NT_SUCCESS(Status) && IoStatus.Information != Size)
        Status = STATUS_END_OF_FILE;
    return Status;
}

static NTSTATUS
Ext2LuksRead(PDEVICE_OBJECT Device, ULONGLONG Offset, PVOID Buffer, ULONG Size)
{
    return Ext2LuksTransfer(IRP_MJ_READ, Device, Offset, Buffer, Size, SL_OVERRIDE_VERIFY_VOLUME);
}

static NTSTATUS
Ext2LuksIoControl(PDEVICE_OBJECT Device, ULONG Code, PVOID In, ULONG InSize,
                  PVOID Out, ULONG OutSize)
{
    IO_STATUS_BLOCK IoStatus = { 0 };
    KEVENT          Event;
    PIRP            Irp;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(Code, Device, In, InSize, Out, OutSize, FALSE,
                                        &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    SetFlag(IoGetNextIrpStackLocation(Irp)->Flags, SL_OVERRIDE_VERIFY_VOLUME);
    return Ext2LuksWaitIrp(Device, Irp, &Event, &IoStatus);
}

/* encryption ****************************************************************/

/* AES-XTS. The masks of the first blocks of the sectors are their encrypted numbers, each
   other one is the one before multiplied by x. Every block of 16 bytes is encrypted on its
   own: a request can begin or end inside a sector of the encryption, which can be larger
   than the ones of the disk, without a change to the rest of the sector */
static NTSTATUS
Ext2LuksCrypt(PEXT2_LUKS_THREAD Thread, ULONGLONG Offset, PUCHAR Data, ULONG Size,
              BOOLEAN Encrypt)
{
    PEXT2_LUKS_DEVICE   Luks = Thread->Luks;
    PULONGLONG          Mask = Thread->Mask, Block, First;
    ULONG               Part, Skip, Count, Words = Luks->SectorSize / 8, i, j;
    ULONGLONG           Number;
    NTSTATUS            Status = STATUS_SUCCESS;

    if (!ExAcquireRundownProtection(&Luks->KeyUse))
        return STATUS_NO_SUCH_DEVICE;

    while (Size && NT_SUCCESS(Status)) {

        Skip = (ULONG)(Offset & (Luks->SectorSize - 1));
        Part = min(Size, EXT2_LUKS_CHUNK - Skip);
        Count = (Skip + Part + Luks->SectorSize - 1) / Luks->SectorSize;
        Number = Luks->Tweak + (Offset - Skip) / 512;

        for (i = 0; i < Count; i++) {
            Mask[i * 2] = Number + (ULONGLONG)i * (Luks->SectorSize / 512);
            Mask[i * 2 + 1] = 0;
        }
        if (fscrypt_aes_ecb(&Thread->Tweak, (PUCHAR)Mask, Count * 16, 1)) {
            Status = STATUS_ENCRYPTION_FAILED;
            break;
        }
        for (i = Count; i-- > 0; ) {
            Block = Mask + (SIZE_T)i * Words;
            Number = Mask[i * 2 + 1];
            Block[0] = Mask[i * 2];
            Block[1] = Number;
        }
        for (i = 0; i < Count; i++) {
            Block = Mask + (SIZE_T)i * Words;
            for (j = 2; j < Words; j += 2) {
                Block[j] = Block[j - 2] << 1 ^ (Block[j - 1] >> 63 ? 0x87 : 0);
                Block[j + 1] = Block[j - 1] << 1 | Block[j - 2] >> 63;
            }
        }

        First = Mask + Skip / 8;
        for (i = 0; i < Part / 8; i++)
            ((ULONGLONG UNALIGNED *)Data)[i] ^= First[i];
        if (fscrypt_aes_ecb(&Thread->Data, Data, Part, Encrypt))
            Status = Encrypt ? STATUS_ENCRYPTION_FAILED : STATUS_DECRYPTION_FAILED;
        for (i = 0; i < Part / 8; i++)
            ((ULONGLONG UNALIGNED *)Data)[i] ^= First[i];

        Data += Part;
        Offset += Part;
        Size -= Part;
    }

    ExReleaseRundownProtection(&Luks->KeyUse);
    return Status;
}

/* how many times the media was changed. The answer also comes while the volume is verified */
static NTSTATUS
Ext2LuksGetChanges(PDEVICE_OBJECT Device, PULONG Changes)
{
    NTSTATUS    Status = STATUS_UNSUCCESSFUL;
    ULONG       i;

    /* the first request after a change or a reset can fail only to report it */
    for (i = 0; i < 3; i++) {
        Status = Ext2LuksIoControl(Device, IOCTL_DISK_CHECK_VERIFY, NULL, 0, Changes, sizeof(ULONG));
        if (Status != STATUS_VERIFY_REQUIRED)
            break;
        IoSetDeviceToVerify(PsGetCurrentThread(), NULL);
    }
    return Status;
}

static NTSTATUS Ext2LuksCheckMedia(PEXT2_LUKS_DEVICE Luks, PIRP Irp);

static IO_COMPLETION_ROUTINE Ext2LuksWritten;

static NTSTATUS
Ext2LuksWritten(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent((PKEVENT)Context, IO_DISK_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* what is in the buffer of the thread, already encrypted, for the request For */
static NTSTATUS
Ext2LuksWriteBuffer(PEXT2_LUKS_THREAD Thread, ULONGLONG Offset, ULONG Size, PIRP For)
{
    PEXT2_LUKS_DEVICE   Luks = Thread->Luks;
    PIRP                Irp = Thread->Irp;
    PIO_STACK_LOCATION  IrpSp;
    PDEVICE_OBJECT      Verify;
    NTSTATUS            Status;

    IoReuseIrp(Irp, STATUS_NOT_SUPPORTED);
    MmInitializeMdl(Thread->Mdl, Thread->Buffer, Size);
    MmBuildMdlForNonPagedPool(Thread->Mdl);
    Irp->MdlAddress = Thread->Mdl;
    Irp->Flags = IRP_NOCACHE;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();

    IrpSp = IoGetNextIrpStackLocation(Irp);
    IrpSp->MajorFunction = IRP_MJ_WRITE;
    IrpSp->Flags = IoGetCurrentIrpStackLocation(For)->Flags;
    IrpSp->Parameters.Write.Length = Size;
    IrpSp->Parameters.Write.ByteOffset.QuadPart = Luks->Offset + Offset;

    KeClearEvent(&Thread->Done);
    IoSetCompletionRoutine(Irp, Ext2LuksWritten, &Thread->Done, TRUE, TRUE, TRUE);
    IoCallDriver(Luks->LowerDevice, Irp);
    KeWaitForSingleObject(&Thread->Done, Executive, KernelMode, FALSE, NULL);
    Irp->MdlAddress = NULL;

    Status = Irp->IoStatus.Status;
    if (NT_SUCCESS(Status) && Irp->IoStatus.Information != Size)
        Status = STATUS_UNEXPECTED_IO_ERROR;

    /* another disk: the thread of the file system has to know which one to verify */
    Verify = IoGetDeviceToVerify(PsGetCurrentThread());
    IoSetDeviceToVerify(PsGetCurrentThread(), NULL);
    if (IoIsErrorUserInduced(Status))
        IoSetHardErrorOrVerifyDevice(For, Verify ? Verify : Luks->RealDevice);
    return Status;
}

static NTSTATUS
Ext2LuksWriteData(PEXT2_LUKS_THREAD Thread, PIRP Irp, ULONGLONG Offset, PUCHAR Data, ULONG Size)
{
    ULONG       Part;
    NTSTATUS    Status = Ext2LuksCheckMedia(Thread->Luks, Irp);

    while (Size && NT_SUCCESS(Status)) {
        Part = min(Size, EXT2_LUKS_WRITE);
        RtlCopyMemory(Thread->Buffer, Data, Part);
        Status = Ext2LuksCrypt(Thread, Offset, Thread->Buffer, Part, TRUE);
        if (NT_SUCCESS(Status))
            Status = Ext2LuksWriteBuffer(Thread, Offset, Part, Irp);
        else
            RtlSecureZeroMemory(Thread->Buffer, Part);
        Data += Part;
        Offset += Part;
        Size -= Part;
    }
    return Status;
}

static KSTART_ROUTINE Ext2LuksThread;

static VOID
Ext2LuksThread(PVOID Context)
{
    PEXT2_LUKS_THREAD   Thread = Context;
    PEXT2_LUKS_DEVICE   Luks = Thread->Luks;
    PIO_STACK_LOCATION  IrpSp;
    PLIST_ENTRY         Entry;
    PIRP                Irp;
    PUCHAR              Data;
    ULONG               Size;
    NTSTATUS            Status;

    /* the readers wait for it, as they would for the disk */
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);

    for (;;) {

        KeWaitForSingleObject(&Luks->Ready, Executive, KernelMode, FALSE, NULL);
        Entry = ExInterlockedRemoveHeadList(&Luks->Queue, &Luks->Lock);
        if (!Entry)
            break;              /* only at the end */

        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        IrpSp = IoGetCurrentIrpStackLocation(Irp);
        Size = IrpSp->Parameters.Read.Length;

        Data = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
        if (!Data)
            Status = STATUS_INSUFFICIENT_RESOURCES;
        else if (IrpSp->MajorFunction == IRP_MJ_WRITE)
            Status = Ext2LuksWriteData(Thread, Irp, IrpSp->Parameters.Write.ByteOffset.QuadPart,
                                       Data, Size);
        else
            Status = Ext2LuksCrypt(Thread, IrpSp->Parameters.Read.ByteOffset.QuadPart,
                                   Data, Size, FALSE);

        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = NT_SUCCESS(Status) ? Size : 0;
        IoCompleteRequest(Irp, IO_DISK_INCREMENT);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* to be written, or already read from the disk */
static VOID
Ext2LuksQueue(PEXT2_LUKS_DEVICE Luks, PIRP Irp)
{
    ExInterlockedInsertTailList(&Luks->Queue, &Irp->Tail.Overlay.ListEntry, &Luks->Lock);
    KeReleaseSemaphore(&Luks->Ready, IO_DISK_INCREMENT, 1, FALSE);
}

/* life of an unlocked volume ************************************************/

/* the key is erased at once, even if files are still open */
static VOID
Ext2LuksClose(PEXT2_LUKS_DEVICE Luks)
{
    ULONG i;

    if (!Luks->Closed) {
        ExWaitForRundownProtectionRelease(&Luks->KeyUse);
        Luks->Closed = TRUE;
        for (i = 0; i < EXT2_LUKS_THREADS; i++) {
            Ext2CryptFreeAes(&Luks->Thread[i].Data);
            Ext2CryptFreeAes(&Luks->Thread[i].Tweak);
            if (Luks->Thread[i].Mask) {
                RtlSecureZeroMemory(Luks->Thread[i].Mask, EXT2_LUKS_CHUNK);
                Ext2FreePool(Luks->Thread[i].Mask, EXT2_LUKS_TAG);
                Luks->Thread[i].Mask = NULL;
            }
        }
    }
}

VOID
Ext2LuksDereference(PEXT2_LUKS_DEVICE Luks)
{
    PDEVICE_OBJECT  Device = Luks->Device;
    ULONG           i;

    if (InterlockedDecrement(&Luks->References))
        return;

    Ext2LuksClose(Luks);
    KeReleaseSemaphore(&Luks->Ready, IO_NO_INCREMENT, EXT2_LUKS_THREADS, FALSE);
    for (i = 0; i < Luks->Threads; i++) {
        KeWaitForSingleObject(Luks->Thread[i].Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Luks->Thread[i].Thread);
    }
    for (i = 0; i < EXT2_LUKS_THREADS; i++) {
        if (Luks->Thread[i].Irp)
            IoFreeIrp(Luks->Thread[i].Irp);
        if (Luks->Thread[i].Mdl)
            IoFreeMdl(Luks->Thread[i].Mdl);
        if (Luks->Thread[i].Buffer)
            Ext2FreePool(Luks->Thread[i].Buffer, EXT2_LUKS_TAG);
    }
    ObDereferenceObject(Luks->LowerDevice);
    Luks->Identifier.Type = 0;
    IoDeleteDevice(Device);
}

/* it isn't used for another mount any more */
static BOOLEAN
Ext2LuksUnlink(PEXT2_LUKS_DEVICE Luks)
{
    BOOLEAN Linked;
    KIRQL   Irql;

    KeAcquireSpinLock(&Ext2LuksLock, &Irql);
    Linked = Luks->Linked;
    if (Linked) {
        RemoveEntryList(&Luks->Link);
        Luks->Linked = FALSE;
    }
    KeReleaseSpinLock(&Ext2LuksLock, Irql);
    return Linked;
}

/* the volume is locked again: its key is erased, and it isn't used for another mount.
   Called when it is asked, or when the disk is removed */
VOID
Ext2LuksForget(PEXT2_LUKS_DEVICE Luks)
{
    if (Ext2LuksUnlink(Luks)) {
        Ext2LuksClose(Luks);
        Ext2LuksDereference(Luks);
    }
}

/* the unlocked volume of this device, with a reference, or NULL */
static PEXT2_LUKS_DEVICE
Ext2LuksFind(PDEVICE_OBJECT RealDevice)
{
    PEXT2_LUKS_DEVICE   Luks = NULL, Found;
    PLIST_ENTRY         Entry;
    KIRQL               Irql;

    KeAcquireSpinLock(&Ext2LuksLock, &Irql);
    for (Entry = Ext2LuksList.Flink; Entry != &Ext2LuksList; Entry = Entry->Flink) {
        Found = CONTAINING_RECORD(Entry, EXT2_LUKS_DEVICE, Link);
        if (Found->RealDevice == RealDevice) {
            Luks = Found;
            InterlockedIncrement(&Luks->References);
            break;
        }
    }
    KeReleaseSpinLock(&Ext2LuksLock, Irql);
    return Luks;
}

/* is it still the same volume? Another card can be in the reader: STATUS_WRONG_VOLUME. With
   other errors it isn't known */
static NTSTATUS
Ext2LuksIsSame(PEXT2_LUKS_DEVICE Luks)
{
    NTSTATUS    Status;
    PUCHAR      Buffer;

    Buffer = Ext2AllocatePool(NonPagedPool, PAGE_SIZE, EXT2_LUKS_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = Ext2LuksRead(Luks->LowerDevice, 0, Buffer, PAGE_SIZE);
    if (NT_SUCCESS(Status) && !RtlEqualMemory(Buffer, Luks->Header, EXT2_LUKS_HEADER))
        Status = STATUS_WRONG_VOLUME;
    Ext2FreePool(Buffer, EXT2_LUKS_TAG);
    return Status;
}

/* Another file system can be mounted on the volume of the disk since, for the new media: it
   must not be asked to verify because of a write of the old one */
static BOOLEAN
Ext2LuksSetVerify(PEXT2_LUKS_DEVICE Luks)
{
    PDEVICE_OBJECT  Device;
    BOOLEAN         Mine = FALSE;
    KIRQL           Irql;

    IoAcquireVpbSpinLock(&Irql);
    if (Luks->RealDevice->Vpb && IsFlagOn(Luks->RealDevice->Vpb->Flags, VPB_MOUNTED)) {
        Device = Luks->RealDevice->Vpb->DeviceObject;
        Mine = Device && Device->DriverObject == Luks->Device->DriverObject &&
               ((PEXT2_VCB)Device->DeviceExtension)->Luks == Luks;
    }
    if (Mine)
        SetFlag(Luks->RealDevice->Flags, DO_VERIFY_VOLUME);
    IoReleaseVpbSpinLock(Irql);
    return Mine;
}

/* Before each write: is the media still the one that was unlocked? The disk refuses a request
   after a change only if a file system is mounted on its volume. None is when it has logical
   volumes: the disk driver would do the write again on the new media */
static NTSTATUS
Ext2LuksCheckMedia(PEXT2_LUKS_DEVICE Luks, PIRP Irp)
{
    ULONG       Changes;
    BOOLEAN     Verify;
    NTSTATUS    Status;

    if (!Luks->Removable)
        return STATUS_SUCCESS;
    Status = Ext2LuksGetChanges(Luks->LowerDevice, &Changes);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Changes == Luks->Changes)
        return Luks->Changed ? STATUS_NO_SUCH_DEVICE : STATUS_SUCCESS;
    Status = Ext2LuksIsSame(Luks);
    if (!NT_SUCCESS(Status) && Status != STATUS_WRONG_VOLUME)
        return Status;          /* asked again for the next write */

    /* the same one is back: the file system verifies it. Another one: nothing is written on it */
    Verify = !IsListEmpty(&Luks->Volumes) || Ext2LuksSetVerify(Luks);
    if (Verify && Irp->Tail.Overlay.Thread)
        IoSetHardErrorOrVerifyDevice(Irp, Luks->RealDevice);
    Luks->Changed = !NT_SUCCESS(Status);
    KeMemoryBarrier();
    Luks->Changes = Changes;
    return Verify ? STATUS_VERIFY_REQUIRED : STATUS_NO_SUCH_DEVICE;
}

/* for a mount: with a reference, that the volume keeps in Vcb->Luks. NULL without an error
   if the volume wasn't unlocked */
NTSTATUS
Ext2LuksGetDevice(PDEVICE_OBJECT RealDevice, PDEVICE_OBJECT *TargetDevice, PEXT2_LUKS_DEVICE *Out)
{
    PEXT2_LUKS_DEVICE   Luks = Ext2LuksFind(RealDevice);
    ULONG               Changes;
    NTSTATUS            Status;

    *Out = NULL;

    if (Luks && !IsListEmpty(&Luks->Volumes)) {
        Ext2LuksDereference(Luks);      /* its logical volumes are mounted, not itself */
        return STATUS_SUCCESS;
    }
    Status = Luks ? Ext2LuksIsSame(Luks) : STATUS_SUCCESS;
    if (!NT_SUCCESS(Status)) {
        if (Status == STATUS_WRONG_VOLUME) {
            Ext2LuksForget(Luks);
            Status = STATUS_SUCCESS;
        }
        Ext2LuksDereference(Luks);
        return Status;
    }
    if (Luks) {
        /* it's mounted again, nothing is left of the old mount */
        if (Luks->Removable && NT_SUCCESS(Ext2LuksGetChanges(Luks->LowerDevice, &Changes))) {
            Luks->Changes = Changes;
            Luks->Changed = FALSE;
        }
        *TargetDevice = Luks->Device;
    }
    *Out = Luks;
    return STATUS_SUCCESS;
}

VOID
Ext2LuksMounted(PEXT2_LUKS_DEVICE Luks)
{
    Luks->Mounted = TRUE;
}

static NTSTATUS
Ext2LuksCreate(PEXT2_LUKS Request, PDEVICE_OBJECT RealDevice, PDEVICE_OBJECT LowerDevice,
               ULONGLONG VolumeSize, PUCHAR Header, PEXT2_LUKS_DEVICE *Out)
{
    PEXT2_LUKS_DEVICE   Luks;
    PEXT2_LUKS_THREAD   Thread;
    PDEVICE_OBJECT      Device;
    HANDLE              Handle = NULL;
    ULONG               Half = Request->KeySize / 2, i;
    NTSTATUS            Status;

    Status = Ext2CryptOpen();
    if (!NT_SUCCESS(Status))
        return Status;

    /* no name, and not a type that can have a file system: only this driver uses it */
    Status = IoCreateDevice(Ext2Global->DiskdevObject->DriverObject, sizeof(EXT2_LUKS_DEVICE),
                            NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &Device);
    if (!NT_SUCCESS(Status))
        return Status;

    Luks = Device->DeviceExtension;
    RtlZeroMemory(Luks, sizeof(EXT2_LUKS_DEVICE));
    Luks->Identifier.Type = EXT2LUK;
    Luks->Identifier.Size = sizeof(EXT2_LUKS_DEVICE);
    Luks->References = 1;
    Luks->Volume = Request->Volume;
    Luks->Device = Device;
    Luks->RealDevice = RealDevice;
    Luks->LowerDevice = LowerDevice;
    ObReferenceObject(LowerDevice);
    Luks->Offset = Request->Offset;
    Luks->Size = Request->Size ? Request->Size : VolumeSize - Request->Offset;
    Luks->Size -= Luks->Size % Request->SectorSize;
    Luks->Tweak = Request->Tweak;
    Luks->SectorSize = Request->SectorSize;
    Luks->Writable = !(Request->Flags & EXT2_LUKS_READ_ONLY) &&
                     NT_SUCCESS(Ext2LuksIoControl(LowerDevice, IOCTL_DISK_IS_WRITABLE,
                                                  NULL, 0, NULL, 0));
    Luks->Removable = BooleanFlagOn(RealDevice->Characteristics, FILE_REMOVABLE_MEDIA);
    /* not on a media that can be replaced by another one just before */
    Luks->Discard = Luks->Writable && !Luks->Removable && (Request->Flags & EXT2_LUKS_DISCARD);
    RtlCopyMemory(Luks->Header, Header, EXT2_LUKS_HEADER);
    ExInitializeRundownProtection(&Luks->KeyUse);
    KeInitializeSpinLock(&Luks->Lock);
    InitializeListHead(&Luks->Queue);
    InitializeListHead(&Luks->Volumes);
    KeInitializeSemaphore(&Luks->Ready, 0, MAXLONG);
    Status = Luks->Removable ? Ext2LuksGetChanges(LowerDevice, &Luks->Changes) : STATUS_SUCCESS;

    Device->DeviceType = LowerDevice->DeviceType;
    Device->Characteristics = LowerDevice->Characteristics & ~FILE_DEVICE_SECURE_OPEN;
    Device->AlignmentRequirement = LowerDevice->AlignmentRequirement;
    Device->StackSize = (CCHAR)(LowerDevice->StackSize + 1);
    SetFlag(Device->Flags, DO_DIRECT_IO);
    ClearFlag(Device->Flags, DO_DEVICE_INITIALIZING);

    for (i = 0; i < EXT2_LUKS_THREADS && NT_SUCCESS(Status); i++) {
        Thread = &Luks->Thread[i];
        Thread->Luks = Luks;
        Status = Ext2CryptInitAes(&Thread->Data, Request->Key, Half);
        if (NT_SUCCESS(Status))
            Status = Ext2CryptInitAes(&Thread->Tweak, Request->Key + Half, Half);
        if (NT_SUCCESS(Status)) {
            Thread->Mask = Ext2AllocatePool(NonPagedPool, EXT2_LUKS_CHUNK, EXT2_LUKS_TAG);
            if (!Thread->Mask)
                Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        if (NT_SUCCESS(Status) && Luks->Writable) {
            KeInitializeEvent(&Thread->Done, NotificationEvent, FALSE);
            Thread->Buffer = Ext2AllocatePool(NonPagedPool, EXT2_LUKS_WRITE, EXT2_LUKS_TAG);
            if (Thread->Buffer)
                Thread->Mdl = IoAllocateMdl(Thread->Buffer, EXT2_LUKS_WRITE, FALSE, FALSE, NULL);
            Thread->Irp = IoAllocateIrp(LowerDevice->StackSize, FALSE);
            if (!Thread->Mdl || !Thread->Irp)
                Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        if (NT_SUCCESS(Status))
            Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                          Ext2LuksThread, Thread);
        if (NT_SUCCESS(Status)) {
            ObReferenceObjectByHandle(Handle, THREAD_ALL_ACCESS, NULL, KernelMode,
                                      &Thread->Thread, NULL);
            ZwClose(Handle);
            Luks->Threads++;
        }
    }

    if (!NT_SUCCESS(Status)) {
        Ext2LuksDereference(Luks);
        return Status;
    }
    *Out = Luks;
    return STATUS_SUCCESS;
}

/* requests of the file system ***********************************************/

static NTSTATUS
Ext2LuksComplete(PIRP Irp, NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static IO_COMPLETION_ROUTINE Ext2LuksReadDone;

static NTSTATUS
Ext2LuksReadDone(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    PEXT2_LUKS_DEVICE   Luks = Context;
    ULONG               Length = IoGetCurrentIrpStackLocation(Irp)->Parameters.Read.Length;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (NT_SUCCESS(Irp->IoStatus.Status) && Irp->IoStatus.Information == Length) {
        Ext2LuksQueue(Luks, Irp);
        return STATUS_MORE_PROCESSING_REQUIRED;
    }
    if (NT_SUCCESS(Irp->IoStatus.Status)) {
        /* the end is missing, and what is there is still encrypted */
        Irp->IoStatus.Status = STATUS_END_OF_FILE;
        Irp->IoStatus.Information = 0;
    }
    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static NTSTATUS
Ext2LuksDispatchData(PEXT2_LUKS_DEVICE Luks, PIRP Irp)
{
    PIO_STACK_LOCATION  IrpSp = IoGetCurrentIrpStackLocation(Irp), Next;
    ULONGLONG           Offset = (ULONGLONG)IrpSp->Parameters.Read.ByteOffset.QuadPart;
    ULONG               Length = IrpSp->Parameters.Read.Length;
    BOOLEAN             Write = IrpSp->MajorFunction == IRP_MJ_WRITE;

    if (Luks->Closed)
        return Ext2LuksComplete(Irp, STATUS_NO_SUCH_DEVICE);
    if (Write && !Luks->Writable)
        return Ext2LuksComplete(Irp, STATUS_MEDIA_WRITE_PROTECTED);
    if (!Length)
        return Ext2LuksComplete(Irp, STATUS_SUCCESS);
    if (Offset > Luks->Size || Length > Luks->Size - Offset || !Irp->MdlAddress ||
        (Offset | Length) & 511)
        return Ext2LuksComplete(Irp, STATUS_INVALID_PARAMETER);

    IoMarkIrpPending(Irp);
    if (Write) {
        Ext2LuksQueue(Luks, Irp);
    } else {
        IoCopyCurrentIrpStackLocationToNext(Irp);
        Next = IoGetNextIrpStackLocation(Irp);
        Next->Parameters.Read.ByteOffset.QuadPart += Luks->Offset;
        IoSetCompletionRoutine(Irp, Ext2LuksReadDone, Luks, TRUE, TRUE, TRUE);
        IoCallDriver(Luks->LowerDevice, Irp);
    }
    return STATUS_PENDING;
}

static IO_COMPLETION_ROUTINE Ext2LuksSizeDone;

/* the size of the volume is the one of the data */
static NTSTATUS
Ext2LuksSizeDone(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    PEXT2_LUKS_DEVICE   Luks = Context;
    PVOID               Out = Irp->AssociatedIrp.SystemBuffer;
    ULONG_PTR           Size = Irp->IoStatus.Information;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (NT_SUCCESS(Irp->IoStatus.Status) && Out) {
        switch (IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode) {
        case IOCTL_DISK_GET_LENGTH_INFO:
            if (Size >= sizeof(GET_LENGTH_INFORMATION))
                ((PGET_LENGTH_INFORMATION)Out)->Length.QuadPart = Luks->Size;
            break;
        case IOCTL_DISK_GET_PARTITION_INFO:
            if (Size >= sizeof(PARTITION_INFORMATION))
                ((PPARTITION_INFORMATION)Out)->PartitionLength.QuadPart = Luks->Size;
            break;
        case IOCTL_DISK_GET_PARTITION_INFO_EX:
            if (Size >= sizeof(PARTITION_INFORMATION_EX))
                ((PPARTITION_INFORMATION_EX)Out)->PartitionLength.QuadPart = Luks->Size;
            break;
        }
    }
    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static IO_COMPLETION_ROUTINE Ext2LuksTrimDone;

static VOID
Ext2LuksMoveRanges(PDEVICE_MANAGE_DATA_SET_ATTRIBUTES Trim, LONGLONG Distance)
{
    PDEVICE_DATA_SET_RANGE  Range = (PDEVICE_DATA_SET_RANGE)((PUCHAR)Trim + Trim->DataSetRangesOffset);
    ULONG                   i;

    for (i = 0; i < Trim->DataSetRangesLength / sizeof(*Range); i++)
        Range[i].StartingOffset += Distance;
}

static NTSTATUS
Ext2LuksTrimDone(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    /* for the caller, as it was */
    Ext2LuksMoveRanges(Irp->AssociatedIrp.SystemBuffer,
                       -(LONGLONG)((PEXT2_LUKS_DEVICE)Context)->Offset);
    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);
    return STATUS_CONTINUE_COMPLETION;
}

/* TRIM shows which parts of the volume are in use: as in Linux, only if the header of the
   volume has the flag for it (allow-discards) */
static BOOLEAN
Ext2LuksCheckTrim(PIRP Irp, ULONGLONG VolumeSize)
{
    PIO_STACK_LOCATION                  IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_MANAGE_DATA_SET_ATTRIBUTES  Trim = Irp->AssociatedIrp.SystemBuffer;
    PDEVICE_DATA_SET_RANGE              Range;
    ULONG                               Size = IrpSp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG                               i;

    if (!Trim || Size < sizeof(*Trim) || Trim->Action != DeviceDsmAction_Trim ||
        (Trim->Flags & DEVICE_DSM_FLAG_ENTIRE_DATA_SET_RANGE) || !Trim->DataSetRangesLength ||
        Trim->DataSetRangesLength % sizeof(*Range) || Trim->DataSetRangesOffset % 8 ||
        Trim->DataSetRangesOffset < sizeof(*Trim) || Trim->DataSetRangesOffset > Size ||
        Trim->DataSetRangesLength > Size - Trim->DataSetRangesOffset)
        return FALSE;

    Range = (PDEVICE_DATA_SET_RANGE)((PUCHAR)Trim + Trim->DataSetRangesOffset);
    for (i = 0; i < Trim->DataSetRangesLength / sizeof(*Range); i++) {
        if (Range[i].StartingOffset < 0 || (ULONGLONG)Range[i].StartingOffset > VolumeSize ||
            Range[i].LengthInBytes > VolumeSize - Range[i].StartingOffset)
            return FALSE;
    }
    return TRUE;
}

static NTSTATUS
Ext2LuksTrim(PEXT2_LUKS_DEVICE Luks, PIRP Irp)
{
    if (Luks->Closed)
        return Ext2LuksComplete(Irp, STATUS_NO_SUCH_DEVICE);
    if (!Luks->Discard)
        return Ext2LuksComplete(Irp, STATUS_NOT_SUPPORTED);
    if (!Ext2LuksCheckTrim(Irp, Luks->Size))
        return Ext2LuksComplete(Irp, STATUS_INVALID_PARAMETER);

    Ext2LuksMoveRanges(Irp->AssociatedIrp.SystemBuffer, (LONGLONG)Luks->Offset);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, Ext2LuksTrimDone, Luks, TRUE, TRUE, TRUE);
    return IoCallDriver(Luks->LowerDevice, Irp);
}

static NTSTATUS
Ext2LuksDispatchControl(PEXT2_LUKS_DEVICE Luks, PIRP Irp)
{
    ULONG Code = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode;
    ULONG Type = DEVICE_TYPE_FROM_CTL_CODE(Code);

    switch (Code) {
    case IOCTL_DISK_IS_WRITABLE:
        if (!Luks->Writable || Luks->Changed)
            return Ext2LuksComplete(Irp, STATUS_MEDIA_WRITE_PROTECTED);
        break;
    case IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES:
        return Ext2LuksTrim(Luks, Irp);
    case IOCTL_STORAGE_QUERY_PROPERTY:
        /* the file system doesn't try it then, and tells it */
        if (!Luks->Discard && Irp->AssociatedIrp.SystemBuffer &&
            IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.InputBufferLength >=
            sizeof(STORAGE_PROPERTY_QUERY) &&
            ((PSTORAGE_PROPERTY_QUERY)Irp->AssociatedIrp.SystemBuffer)->PropertyId ==
            StorageDeviceTrimProperty)
            return Ext2LuksComplete(Irp, STATUS_NOT_SUPPORTED);
        break;
    case IOCTL_DISK_GET_LENGTH_INFO:
    case IOCTL_DISK_GET_PARTITION_INFO:
    case IOCTL_DISK_GET_PARTITION_INFO_EX:
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, Ext2LuksSizeDone, Luks, TRUE, TRUE, TRUE);
        return IoCallDriver(Luks->LowerDevice, Irp);
    }

    /* what can change the disk (its partitions, commands of the disk itself...) needs the
       right to write. The managers of the volumes and of the letters also ask for it */
    if (((Code >> 14) & FILE_WRITE_ACCESS) && Type != IOCTL_VOLUME_BASE &&
        Type != MOUNTDEVCONTROLTYPE)
        return Ext2LuksComplete(Irp, Luks->Writable ? STATUS_INVALID_DEVICE_REQUEST :
                                                      STATUS_MEDIA_WRITE_PROTECTED);

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Luks->LowerDevice, Irp);
}

/* requests to a logical volume **********************************************/

static VOID
Ext2LvVolumeName(PUNICODE_STRING Name, ULONG Number);

static PEXT2_LUKS_SEGMENT
Ext2LvSegment(PEXT2_LV_DEVICE Volume, ULONGLONG Offset, PULONGLONG Start)
{
    ULONG i;

    for (i = 0, *Start = 0; i < Volume->Count; *Start += Volume->Segment[i++].Size) {
        if (Offset - *Start < Volume->Segment[i].Size)
            return &Volume->Segment[i];
    }
    return NULL;
}

/* The disk was reset, or has another media. It only knows the encrypted volume, where no
   file system would ever verify anything: each logical volume is verified instead, and
   refuses its requests until then as the disk would. It can be called by a completion
   routine */
static VOID
Ext2LvSetVerify(PEXT2_LV_DEVICE Volume, PIRP Irp)
{
    PDEVICE_OBJECT  RealDevice = Volume->Luks->RealDevice;
    KIRQL           Irql;

    InterlockedIncrement(&Volume->Luks->Resets);
    /* no file system answers there, except if the disk has another media now */
    IoAcquireVpbSpinLock(&Irql);
    if (!RealDevice->Vpb || !IsFlagOn(RealDevice->Vpb->Flags, VPB_MOUNTED) ||
        IsFlagOn(RealDevice->Vpb->Flags, VPB_RAW_MOUNT))
        ClearFlag(RealDevice->Flags, DO_VERIFY_VOLUME);
    IoReleaseVpbSpinLock(Irql);
    SetFlag(Volume->Device->Flags, DO_VERIFY_VOLUME);
    IoSetHardErrorOrVerifyDevice(Irp, Volume->Device);
}

/* must the volume be verified before this request? */
static BOOLEAN
Ext2LvMustVerify(PEXT2_LV_DEVICE Volume, PIRP Irp)
{
    LONG Resets = Volume->Luks->Resets;

    if (Volume->Resets != Resets) {
        Volume->Resets = Resets;
        SetFlag(Volume->Device->Flags, DO_VERIFY_VOLUME);
    }
    if (!IsFlagOn(Volume->Device->Flags, DO_VERIFY_VOLUME) ||
        IsFlagOn(IoGetCurrentIrpStackLocation(Irp)->Flags, SL_OVERRIDE_VERIFY_VOLUME))
        return FALSE;
    IoSetHardErrorOrVerifyDevice(Irp, Volume->Device);
    return TRUE;
}

static WORKER_THREAD_ROUTINE Ext2LvTransferParts;

static VOID
Ext2LvTransferParts(PVOID Context)
{
    PEXT2_LV_WORK       Work = Context;
    PEXT2_LV_DEVICE     Volume = Work->Volume;
    PIRP                Irp = Work->Irp;
    PIO_STACK_LOCATION  IrpSp = IoGetCurrentIrpStackLocation(Irp);
    ULONGLONG           Offset = IrpSp->Parameters.Read.ByteOffset.QuadPart, Start;
    ULONG               Size = IrpSp->Parameters.Read.Length, Part, Done = 0;
    PEXT2_LUKS_SEGMENT  Segment;
    PUCHAR              Data, Buffer;
    NTSTATUS            Status = STATUS_SUCCESS;

    Ext2FreePool(Work, EXT2_LUKS_TAG);
    Data = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    Buffer = Ext2AllocatePool(NonPagedPool, EXT2_LUKS_CHUNK, EXT2_LUKS_TAG);
    if (!Data || !Buffer)
        Status = STATUS_INSUFFICIENT_RESOURCES;

    while (Done < Size && NT_SUCCESS(Status)) {
        Segment = Ext2LvSegment(Volume, Offset + Done, &Start);
        if (!Segment) {
            Status = STATUS_INVALID_PARAMETER;
            break;
        }
        Start = Offset + Done - Start;
        Part = min(Size - Done, EXT2_LUKS_CHUNK);
        Part = (ULONG)min((ULONGLONG)Part, Segment->Size - Start);
        if (IrpSp->MajorFunction == IRP_MJ_WRITE) {
            RtlCopyMemory(Buffer, Data + Done, Part);
            Status = Ext2LuksTransfer(IRP_MJ_WRITE, Volume->Luks->Device, Segment->Offset + Start,
                                      Buffer, Part, IrpSp->Flags);
        } else {
            Status = Ext2LuksTransfer(IRP_MJ_READ, Volume->Luks->Device, Segment->Offset + Start,
                                      Buffer, Part, IrpSp->Flags);
            if (NT_SUCCESS(Status))
                RtlCopyMemory(Data + Done, Buffer, Part);
        }
        Done += Part;
    }

    if (Buffer) {
        RtlSecureZeroMemory(Buffer, EXT2_LUKS_CHUNK);
        Ext2FreePool(Buffer, EXT2_LUKS_TAG);
    }
    if (Status == STATUS_VERIFY_REQUIRED) {
        IoSetDeviceToVerify(PsGetCurrentThread(), NULL);
        Ext2LvSetVerify(Volume, Irp);
    }
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = NT_SUCCESS(Status) ? Size : 0;
    IoCompleteRequest(Irp, IO_DISK_INCREMENT);
    ExReleaseRundownProtection(&Volume->Use);
}

static IO_COMPLETION_ROUTINE Ext2LvDone;

static NTSTATUS
Ext2LvDone(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    PEXT2_LV_DEVICE Volume = Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Irp->IoStatus.Status == STATUS_VERIFY_REQUIRED)
        Ext2LvSetVerify(Volume, Irp);
    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);
    ExReleaseRundownProtection(&Volume->Use);
    return STATUS_CONTINUE_COMPLETION;
}

/* the request is for the disk, not for a part of it */
static NTSTATUS
Ext2LvForward(PEXT2_LV_DEVICE Volume, PIRP Irp)
{
    if (!ExAcquireRundownProtection(&Volume->Use))
        return Ext2LuksComplete(Irp, STATUS_NO_SUCH_DEVICE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, Ext2LvDone, Volume, TRUE, TRUE, TRUE);
    return IoCallDriver(Volume->Luks->Device, Irp);
}

static NTSTATUS
Ext2LvDispatchData(PEXT2_LV_DEVICE Volume, PIRP Irp)
{
    PIO_STACK_LOCATION  IrpSp = IoGetCurrentIrpStackLocation(Irp);
    ULONGLONG           Offset = (ULONGLONG)IrpSp->Parameters.Read.ByteOffset.QuadPart, Start;
    ULONG               Length = IrpSp->Parameters.Read.Length;
    PEXT2_LUKS_SEGMENT  Segment;
    PEXT2_LV_WORK       Work;

    if (IrpSp->MajorFunction == IRP_MJ_WRITE && !Volume->Writable)
        return Ext2LuksComplete(Irp, STATUS_MEDIA_WRITE_PROTECTED);
    if (!Length)
        return Ext2LuksComplete(Irp, STATUS_SUCCESS);
    if (Offset > Volume->Size || Length > Volume->Size - Offset || !Irp->MdlAddress)
        return Ext2LuksComplete(Irp, STATUS_INVALID_PARAMETER);
    if (!ExAcquireRundownProtection(&Volume->Use))
        return Ext2LuksComplete(Irp, STATUS_NO_SUCH_DEVICE);
    if (Ext2LvMustVerify(Volume, Irp)) {
        ExReleaseRundownProtection(&Volume->Use);
        return Ext2LuksComplete(Irp, STATUS_VERIFY_REQUIRED);
    }

    Segment = Ext2LvSegment(Volume, Offset, &Start);
    if (Segment && Length <= Segment->Size - (Offset - Start)) {
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoGetNextIrpStackLocation(Irp)->Parameters.Read.ByteOffset.QuadPart =
            Segment->Offset + (Offset - Start);
        IoSetCompletionRoutine(Irp, Ext2LvDone, Volume, TRUE, TRUE, TRUE);
        return IoCallDriver(Volume->Luks->Device, Irp);
    }

    Work = Ext2AllocatePool(NonPagedPool, sizeof(EXT2_LV_WORK), EXT2_LUKS_TAG);
    if (!Work) {
        ExReleaseRundownProtection(&Volume->Use);
        return Ext2LuksComplete(Irp, STATUS_INSUFFICIENT_RESOURCES);
    }
    Work->Volume = Volume;
    Work->Irp = Irp;
    IoMarkIrpPending(Irp);
    ExInitializeWorkItem(&Work->Item, Ext2LvTransferParts, Work);
    ExQueueWorkItem(&Work->Item, CriticalWorkQueue);
    return STATUS_PENDING;
}

/* a structure that begins with the size of what follows it, a USHORT */
static NTSTATUS
Ext2LvReturnSized(PIRP Irp, ULONG Header, const VOID *Data, USHORT Size)
{
    PUCHAR      Out = Irp->AssociatedIrp.SystemBuffer;
    ULONG       Max = IoGetCurrentIrpStackLocation(Irp)->
                      Parameters.DeviceIoControl.OutputBufferLength;
    ULONG       Least = Header + sizeof(WCHAR);     /* with its alignment */
    NTSTATUS    Status = STATUS_SUCCESS;

    if (!Out || Max < Least)
        return Ext2LuksComplete(Irp, STATUS_INVALID_PARAMETER);
    RtlZeroMemory(Out, Least);
    RtlCopyMemory(Out, &Size, sizeof(USHORT));
    if (Max >= Header + Size) {
        RtlCopyMemory(Out + Header, Data, Size);
        Irp->IoStatus.Information = Header + Size;
    } else {
        Status = STATUS_BUFFER_OVERFLOW;
        Irp->IoStatus.Information = Least;
    }
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS
Ext2LvReturn(PIRP Irp, const VOID *Data, ULONG Size)
{
    if (!Irp->AssociatedIrp.SystemBuffer || IoGetCurrentIrpStackLocation(Irp)->
        Parameters.DeviceIoControl.OutputBufferLength < Size)
        return Ext2LuksComplete(Irp, STATUS_BUFFER_TOO_SMALL);
    RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, Data, Size);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = Size;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* the questions of Windows to a volume */
/* the ranges of the volume become the ones of its segments */
static NTSTATUS
Ext2LvTrim(PEXT2_LV_DEVICE Volume, PIRP Irp)
{
    PDEVICE_MANAGE_DATA_SET_ATTRIBUTES  Trim = Irp->AssociatedIrp.SystemBuffer;
    PDEVICE_DATA_SET_RANGE              Range;
    PEXT2_LUKS_SEGMENT                  Segment;
    PEXT2_LV_TRIM                       Out;
    ULONGLONG                           Offset, Left, Part, Start;
    ULONG                               Count = 0, i;
    NTSTATUS                            Status = STATUS_SUCCESS;

    if (!Volume->Writable || !Volume->Luks->Discard || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return Ext2LuksComplete(Irp, STATUS_NOT_SUPPORTED);
    if (!Ext2LuksCheckTrim(Irp, Volume->Size))
        return Ext2LuksComplete(Irp, STATUS_INVALID_PARAMETER);
    Out = Ext2AllocatePool(NonPagedPool, sizeof(EXT2_LV_TRIM), EXT2_LUKS_TAG);
    if (!Out)
        return Ext2LuksComplete(Irp, STATUS_INSUFFICIENT_RESOURCES);
    if (!ExAcquireRundownProtection(&Volume->Use)) {
        Ext2FreePool(Out, EXT2_LUKS_TAG);
        return Ext2LuksComplete(Irp, STATUS_NO_SUCH_DEVICE);
    }

    RtlZeroMemory(Out, sizeof(EXT2_LV_TRIM));
    Out->Attributes.Size = sizeof(Out->Attributes);
    Out->Attributes.Action = DeviceDsmAction_Trim;
    Out->Attributes.Flags = Trim->Flags;
    Out->Attributes.DataSetRangesOffset = FIELD_OFFSET(EXT2_LV_TRIM, Ranges);

    Range = (PDEVICE_DATA_SET_RANGE)((PUCHAR)Trim + Trim->DataSetRangesOffset);
    for (i = 0; i < Trim->DataSetRangesLength / sizeof(*Range) && NT_SUCCESS(Status); i++) {
        Offset = (ULONGLONG)Range[i].StartingOffset;
        for (Left = Range[i].LengthInBytes; Left && NT_SUCCESS(Status); Left -= Part) {
            Segment = Ext2LvSegment(Volume, Offset, &Start);
            if (!Segment) {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Part = min(Left, Segment->Size - (Offset - Start));
            Out->Ranges[Count].StartingOffset = (LONGLONG)(Segment->Offset + (Offset - Start));
            Out->Ranges[Count].LengthInBytes = Part;
            Offset += Part;
            if (++Count == EXT2_LV_TRIM_RANGES) {
                Out->Attributes.DataSetRangesLength = sizeof(Out->Ranges);
                Status = Ext2LuksIoControl(Volume->Luks->Device,
                                           IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES,
                                           Out, sizeof(*Out), NULL, 0);
                Count = 0;
            }
        }
    }
    if (Count && NT_SUCCESS(Status)) {
        Out->Attributes.DataSetRangesLength = Count * sizeof(DEVICE_DATA_SET_RANGE);
        Status = Ext2LuksIoControl(Volume->Luks->Device,
                                   IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES, Out,
                                   Out->Attributes.DataSetRangesOffset +
                                   Out->Attributes.DataSetRangesLength, NULL, 0);
    }

    ExReleaseRundownProtection(&Volume->Use);
    Ext2FreePool(Out, EXT2_LUKS_TAG);
    return Ext2LuksComplete(Irp, Status);
}

static NTSTATUS
Ext2LvDispatchControl(PEXT2_LV_DEVICE Volume, PIRP Irp)
{
    PIO_STACK_LOCATION  IrpSp = IoGetCurrentIrpStackLocation(Irp);

    switch (IrpSp->Parameters.DeviceIoControl.IoControlCode) {

    case IOCTL_DISK_IS_WRITABLE:
        return Volume->Writable ? Ext2LvForward(Volume, Irp) :
                                  Ext2LuksComplete(Irp, STATUS_MEDIA_WRITE_PROTECTED);

    case IOCTL_DISK_GET_DRIVE_GEOMETRY:
    case IOCTL_STORAGE_GET_MEDIA_TYPES:
        return Ext2LvReturn(Irp, &Volume->Geometry, sizeof(DISK_GEOMETRY));

    case IOCTL_DISK_GET_DRIVE_GEOMETRY_EX: {
        struct { DISK_GEOMETRY Geometry; LARGE_INTEGER Size; } Out;

        Out.Geometry = Volume->Geometry;
        Out.Size.QuadPart = Volume->Size;
        return Ext2LvReturn(Irp, &Out, sizeof(Out));
    }

    case IOCTL_DISK_GET_LENGTH_INFO: {
        GET_LENGTH_INFORMATION Out;

        Out.Length.QuadPart = Volume->Size;
        return Ext2LvReturn(Irp, &Out, sizeof(Out));
    }

    case IOCTL_DISK_GET_PARTITION_INFO: {
        PARTITION_INFORMATION Out;

        RtlZeroMemory(&Out, sizeof(Out));
        Out.PartitionLength.QuadPart = Volume->Size;
        Out.PartitionNumber = 1;
        Out.PartitionType = 0x83;       /* Linux */
        Out.RecognizedPartition = TRUE;
        return Ext2LvReturn(Irp, &Out, sizeof(Out));
    }

    case IOCTL_DISK_GET_PARTITION_INFO_EX: {
        PARTITION_INFORMATION_EX Out;

        RtlZeroMemory(&Out, sizeof(Out));
        Out.PartitionStyle = PARTITION_STYLE_MBR;
        Out.PartitionLength.QuadPart = Volume->Size;
        Out.PartitionNumber = 1;
        Out.Mbr.PartitionType = 0x83;
        Out.Mbr.RecognizedPartition = TRUE;
        return Ext2LvReturn(Irp, &Out, sizeof(Out));
    }

    case IOCTL_VOLUME_GET_GPT_ATTRIBUTES: {
        VOLUME_GET_GPT_ATTRIBUTES_INFORMATION Out;

        Out.GptAttributes = 0;
        return Ext2LvReturn(Irp, &Out, sizeof(Out));
    }

    case IOCTL_MOUNTDEV_QUERY_DEVICE_NAME: {
        WCHAR           Buffer[48];
        UNICODE_STRING  Name = { 0, sizeof(Buffer), Buffer };

        Ext2LvVolumeName(&Name, Volume->Number);
        return Ext2LvReturnSized(Irp, FIELD_OFFSET(MOUNTDEV_NAME, Name), Buffer, Name.Length);
    }

    case IOCTL_MOUNTDEV_QUERY_UNIQUE_ID: {
        /* Windows remembers its letter with it */
        CHAR Id[8 + sizeof(Volume->Id)];

        RtlCopyMemory(Id, "LinuxLV ", 8);
        RtlCopyMemory(Id + 8, Volume->Id, sizeof(Volume->Id));
        return Ext2LvReturnSized(Irp, FIELD_OFFSET(MOUNTDEV_UNIQUE_ID, UniqueId), Id, sizeof(Id));
    }

    case IOCTL_MOUNTDEV_LINK_CREATED:
    case IOCTL_MOUNTDEV_LINK_DELETED:
    case IOCTL_VOLUME_ONLINE:
        return Ext2LuksComplete(Irp, STATUS_SUCCESS);

    case IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES:
        return Ext2LvTrim(Volume, Irp);

    case IOCTL_DISK_CHECK_VERIFY:
    case IOCTL_STORAGE_CHECK_VERIFY:
    case IOCTL_STORAGE_CHECK_VERIFY2:
        /* is there still a media, and how many times it was changed */
    case IOCTL_STORAGE_GET_HOTPLUG_INFO:
    case IOCTL_STORAGE_QUERY_PROPERTY:
        /* the disk: size of its sectors, SSD or not, can be unplugged or not */
        return Ext2LvForward(Volume, Irp);
    }

    return Ext2LuksComplete(Irp, STATUS_INVALID_DEVICE_REQUEST);
}

static NTSTATUS
Ext2LvDispatch(PEXT2_LV_DEVICE Volume, PIRP Irp)
{
    switch (IoGetCurrentIrpStackLocation(Irp)->MajorFunction) {
    case IRP_MJ_CREATE:
    case IRP_MJ_CLEANUP:
    case IRP_MJ_CLOSE:
    case IRP_MJ_SHUTDOWN:
        return Ext2LuksComplete(Irp, STATUS_SUCCESS);
    case IRP_MJ_FLUSH_BUFFERS:
        return Ext2LvForward(Volume, Irp);
    case IRP_MJ_READ:
    case IRP_MJ_WRITE:
        return Ext2LvDispatchData(Volume, Irp);
    case IRP_MJ_DEVICE_CONTROL:
        return Ext2LvDispatchControl(Volume, Irp);
    }
    return Ext2LuksComplete(Irp, STATUS_INVALID_DEVICE_REQUEST);
}

NTSTATUS
Ext2LuksDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PEXT2_LUKS_DEVICE Luks = DeviceObject->DeviceExtension;

    if (Luks->Identifier.Type == EXT2LVD)
        return Ext2LvDispatch(DeviceObject->DeviceExtension, Irp);

    switch (IoGetCurrentIrpStackLocation(Irp)->MajorFunction) {
    case IRP_MJ_READ:
    case IRP_MJ_WRITE:
        return Ext2LuksDispatchData(Luks, Irp);
    case IRP_MJ_DEVICE_CONTROL:
        return Ext2LuksDispatchControl(Luks, Irp);
    case IRP_MJ_FLUSH_BUFFERS:
    case IRP_MJ_SHUTDOWN:
    case IRP_MJ_PNP:
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(Luks->LowerDevice, Irp);
    }
    return Ext2LuksComplete(Irp, STATUS_INVALID_DEVICE_REQUEST);
}

/* letters *******************************************************************/

typedef struct _EXT2_LUKS_NAME {
    UNICODE_STRING  Name;
    WCHAR           Buffer[48];
} EXT2_LUKS_NAME, *PEXT2_LUKS_NAME;

static VOID
Ext2LuksAppend(PUNICODE_STRING Name, PCWSTR Prefix, ULONG Value)
{
    WCHAR           Digits[12];
    UNICODE_STRING  Number;

    Number.Buffer = Digits;
    Number.Length = 0;
    Number.MaximumLength = sizeof(Digits);
    RtlIntegerToUnicodeString(Value, 10, &Number);
    RtlAppendUnicodeToString(Name, Prefix);
    RtlAppendUnicodeStringToString(Name, &Number);
}

static VOID
Ext2LvVolumeName(PUNICODE_STRING Name, ULONG Number)
{
    Ext2LuksAppend(Name, L"\\Device\\Ext2LuksVolume", Number);
}

static VOID
Ext2LuksVolumeName(PEXT2_LUKS_NAME Name, ULONG Volume, BOOLEAN Root)
{
    Name->Name.Buffer = Name->Buffer;
    Name->Name.Length = 0;
    Name->Name.MaximumLength = sizeof(Name->Buffer);
    Ext2LuksAppend(&Name->Name, L"\\Device\\HarddiskVolume", Volume);
    if (Root)
        RtlAppendUnicodeToString(&Name->Name, L"\\");
}

/* the letter of the volume, 0 if it has none. With Delete, it loses it */
static WCHAR
Ext2LuksLetter(PDEVICE_OBJECT MountManager, PUNICODE_STRING Volume, BOOLEAN Delete)
{
    static const WCHAR      Prefix[] = L"\\DosDevices\\";
    PMOUNTMGR_MOUNT_POINT   In;
    PMOUNTMGR_MOUNT_POINTS  Out;
    ULONG                   InSize = sizeof(MOUNTMGR_MOUNT_POINT) + 64 * sizeof(WCHAR);
    ULONG                   OutSize = 16 * 1024, i;
    WCHAR                   Letter = 0;

    In = Ext2AllocatePool(PagedPool, InSize, EXT2_LUKS_TAG);
    Out = Ext2AllocatePool(PagedPool, OutSize, EXT2_LUKS_TAG);
    if (!In || !Out)
        goto errorout;

    RtlZeroMemory(In, InSize);
    In->DeviceNameOffset = sizeof(MOUNTMGR_MOUNT_POINT);
    In->DeviceNameLength = Volume->Length;
    RtlCopyMemory(In + 1, Volume->Buffer, Volume->Length);
    if (!NT_SUCCESS(Ext2LuksIoControl(MountManager, IOCTL_MOUNTMGR_QUERY_POINTS,
                                      In, InSize, Out, OutSize)))
        goto errorout;

    for (i = 0; i < Out->NumberOfMountPoints && !Letter; i++) {
        PMOUNTMGR_MOUNT_POINT   Point = &Out->MountPoints[i];
        PWCHAR                  Link = (PWCHAR)((PUCHAR)Out + Point->SymbolicLinkNameOffset);

        if (Point->SymbolicLinkNameLength == sizeof(Prefix) + sizeof(WCHAR) &&
            RtlEqualMemory(Link, Prefix, sizeof(Prefix) - sizeof(WCHAR)) &&
            Link[ARRAYSIZE(Prefix)] == L':')
            Letter = Link[ARRAYSIZE(Prefix) - 1];
    }

    if (Letter && Delete) {
        PWCHAR Link = (PWCHAR)(In + 1);

        RtlZeroMemory(In, InSize);
        In->SymbolicLinkNameOffset = sizeof(MOUNTMGR_MOUNT_POINT);
        In->SymbolicLinkNameLength = sizeof(Prefix) + sizeof(WCHAR);
        RtlCopyMemory(Link, Prefix, sizeof(Prefix));
        Link[ARRAYSIZE(Prefix) - 1] = Letter;
        Link[ARRAYSIZE(Prefix)] = L':';
        Ext2LuksIoControl(MountManager, IOCTL_MOUNTMGR_DELETE_POINTS, In, InSize, Out, OutSize);
    }

errorout:
    if (In)
        Ext2FreePool(In, EXT2_LUKS_TAG);
    if (Out)
        Ext2FreePool(Out, EXT2_LUKS_TAG);
    return Letter;
}

/* Windows doesn't know the partitions of Linux: tell it that there is one, as the
   service does for the volumes that aren't encrypted, it chooses the letter. If it
   was told not to give one, take the first that is free: it was asked to open it.
   Returns FALSE if it had one */
static BOOLEAN
Ext2LuksGiveLetter(PDEVICE_OBJECT MountManager, PUNICODE_STRING Volume)
{
    PMOUNTMGR_CREATE_POINT_INPUT    Point;
    PMOUNTMGR_TARGET_NAME           Target;
    WCHAR                           Link[] = L"\\DosDevices\\D:";
    ULONG                           LinkSize = sizeof(Link) - sizeof(WCHAR), Size;

    if (Ext2LuksLetter(MountManager, Volume, FALSE))
        return FALSE;

    Size = sizeof(MOUNTMGR_CREATE_POINT_INPUT) + LinkSize + Volume->Length;
    Point = Ext2AllocatePool(PagedPool, Size, EXT2_LUKS_TAG);
    if (!Point)
        return FALSE;

    Target = (PMOUNTMGR_TARGET_NAME)Point;
    Target->DeviceNameLength = Volume->Length;
    RtlCopyMemory(Target->DeviceName, Volume->Buffer, Volume->Length);
    Ext2LuksIoControl(MountManager, IOCTL_MOUNTMGR_VOLUME_ARRIVAL_NOTIFICATION, Target,
                      FIELD_OFFSET(MOUNTMGR_TARGET_NAME, DeviceName) + Volume->Length, NULL, 0);

    if (!Ext2LuksLetter(MountManager, Volume, FALSE)) {
        Point->SymbolicLinkNameOffset = sizeof(MOUNTMGR_CREATE_POINT_INPUT);
        Point->SymbolicLinkNameLength = (USHORT)LinkSize;
        Point->DeviceNameOffset = (USHORT)(sizeof(MOUNTMGR_CREATE_POINT_INPUT) + LinkSize);
        Point->DeviceNameLength = Volume->Length;
        RtlCopyMemory((PUCHAR)Point + Point->DeviceNameOffset, Volume->Buffer, Volume->Length);
        for (; Link[12] <= L'Z'; Link[12]++) {
            RtlCopyMemory(Point + 1, Link, LinkSize);
            if (NT_SUCCESS(Ext2LuksIoControl(MountManager, IOCTL_MOUNTMGR_CREATE_POINT,
                                             Point, Size, NULL, 0)))
                break;
        }
    }
    Ext2FreePool(Point, EXT2_LUKS_TAG);
    return TRUE;
}

/* it isn't a volume any more, nothing of it is kept */
static VOID
Ext2LuksDeletePoints(PDEVICE_OBJECT MountManager, PUNICODE_STRING Volume)
{
    PMOUNTMGR_MOUNT_POINT   In;
    PVOID                   Out;
    ULONG                   InSize = sizeof(MOUNTMGR_MOUNT_POINT) + Volume->Length;

    In = Ext2AllocatePool(PagedPool, InSize, EXT2_LUKS_TAG);
    Out = Ext2AllocatePool(PagedPool, 16 * 1024, EXT2_LUKS_TAG);
    if (In && Out) {
        RtlZeroMemory(In, InSize);
        In->DeviceNameOffset = sizeof(MOUNTMGR_MOUNT_POINT);
        In->DeviceNameLength = Volume->Length;
        RtlCopyMemory(In + 1, Volume->Buffer, Volume->Length);
        Ext2LuksIoControl(MountManager, IOCTL_MOUNTMGR_DELETE_POINTS, In, InSize, Out, 16 * 1024);
    }
    if (In)
        Ext2FreePool(In, EXT2_LUKS_TAG);
    if (Out)
        Ext2FreePool(Out, EXT2_LUKS_TAG);
}

/* with a reference on *File */
static PDEVICE_OBJECT
Ext2LuksMountManager(PFILE_OBJECT *File)
{
    UNICODE_STRING  Name;
    PDEVICE_OBJECT  Device;

    RtlInitUnicodeString(&Name, MOUNTMGR_DEVICE_NAME);
    if (NT_SUCCESS(IoGetDeviceObjectPointer(&Name, FILE_READ_ATTRIBUTES, File, &Device)))
        return Device;
    return NULL;
}

/* commands ******************************************************************/

static HANDLE
Ext2LuksOpenName(PUNICODE_STRING Name, BOOLEAN Root, NTSTATUS *Status)
{
    OBJECT_ATTRIBUTES   Attributes;
    IO_STATUS_BLOCK     IoStatus;
    HANDLE              Handle = NULL;

    InitializeObjectAttributes(&Attributes, Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    *Status = ZwCreateFile(&Handle, (Root ? FILE_LIST_DIRECTORY : FILE_READ_DATA) | SYNCHRONIZE,
                           &Attributes, &IoStatus, NULL, 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                           FILE_SYNCHRONOUS_IO_NONALERT | (Root ? FILE_DIRECTORY_FILE : 0),
                           NULL, 0);
    return NT_SUCCESS(*Status) ? Handle : NULL;
}

static HANDLE
Ext2LuksOpenVolume(ULONG Volume, BOOLEAN Root, NTSTATUS *Status)
{
    EXT2_LUKS_NAME Name;

    Ext2LuksVolumeName(&Name, Volume, Root);
    return Ext2LuksOpenName(&Name.Name, Root, Status);
}

static NTSTATUS
Ext2LuksFsControl(HANDLE Handle, ULONG Code)
{
    IO_STATUS_BLOCK IoStatus;

    return ZwFsControlFile(Handle, NULL, NULL, NULL, &IoStatus, Code, NULL, 0, NULL, 0);
}

/* the Explorer closes what it has when it is told of the attempt */
static NTSTATUS
Ext2LuksLockVolume(HANDLE Handle)
{
    LARGE_INTEGER   Wait;
    ULONG           i;
    NTSTATUS        Status = STATUS_SUCCESS;

    for (i = 0; i < 10; i++) {
        Status = Ext2LuksFsControl(Handle, FSCTL_LOCK_VOLUME);
        if (NT_SUCCESS(Status))
            break;
        Wait.QuadPart = (LONGLONG)-200 * 1000 * 10;         /* 0.2 second */
        KeDelayExecutionThread(KernelMode, FALSE, &Wait);
    }
    return Status;
}

/* logical volumes ***********************************************************/

static WORKER_THREAD_ROUTINE Ext2LuksUnregister;

/* not in the notification itself, that it waits for */
static VOID
Ext2LuksUnregister(PVOID Context)
{
    PEXT2_LUKS_REMOVAL Removal = Context;

    IoUnregisterPlugPlayNotificationEx(Removal->Luks->Notification);
    Ext2LuksDereference(Removal->Luks);
    Ext2FreePool(Removal, EXT2_LUKS_TAG);
}

/* all of them, or none if files are open, without Force */
static NTSTATUS
Ext2LuksRemoveVolumes(PEXT2_LUKS_DEVICE Luks, BOOLEAN Force)
{
    EXT2_LUKS_NAME      Name;
    PEXT2_LUKS_REMOVAL  Removal;
    PEXT2_LV_DEVICE     Volume;
    PDEVICE_OBJECT      MountManager;
    PFILE_OBJECT        File;
    PLIST_ENTRY         Entry;
    NTSTATUS            Status, Result = STATUS_SUCCESS;

    for (Entry = Luks->Volumes.Flink; Entry != &Luks->Volumes; Entry = Entry->Flink) {
        Volume = CONTAINING_RECORD(Entry, EXT2_LV_DEVICE, Link);
        RtlInitEmptyUnicodeString(&Name.Name, Name.Buffer, sizeof(Name.Buffer));
        Ext2LvVolumeName(&Name.Name, Volume->Number);
        Volume->Handle = NULL;
        if (NT_SUCCESS(Result) || Force) {
            Volume->Handle = Ext2LuksOpenName(&Name.Name, FALSE, &Status);
            if (Volume->Handle && !NT_SUCCESS(Ext2LuksLockVolume(Volume->Handle)))
                Result = STATUS_SHARING_VIOLATION;
        }
    }

    if (!NT_SUCCESS(Result) && !Force) {
        for (Entry = Luks->Volumes.Flink; Entry != &Luks->Volumes; Entry = Entry->Flink) {
            Volume = CONTAINING_RECORD(Entry, EXT2_LV_DEVICE, Link);
            if (Volume->Handle) {
                Ext2LuksFsControl(Volume->Handle, FSCTL_UNLOCK_VOLUME);
                ZwClose(Volume->Handle);
            }
        }
        return Result;
    }

    MountManager = Ext2LuksMountManager(&File);
    while (!IsListEmpty(&Luks->Volumes)) {
        Volume = CONTAINING_RECORD(RemoveHeadList(&Luks->Volumes), EXT2_LV_DEVICE, Link);
        if (MountManager) {
            RtlInitEmptyUnicodeString(&Name.Name, Name.Buffer, sizeof(Name.Buffer));
            Ext2LvVolumeName(&Name.Name, Volume->Number);
            Ext2LuksDeletePoints(MountManager, &Name.Name);
        }
        if (Volume->Handle) {
            Ext2LuksFsControl(Volume->Handle, FSCTL_DISMOUNT_VOLUME);
            ZwClose(Volume->Handle);
        }

        /* the file system can still have it, and only gets errors from now on */
        ExWaitForRundownProtectionRelease(&Volume->Use);
        Ext2FreePool(Volume->Segment, EXT2_LUKS_TAG);
        Ext2LuksDereference(Volume->Luks);
        IoDeleteDevice(Volume->Device);
    }
    if (MountManager)
        ObDereferenceObject(File);

    if (Luks->File) {
        ObDereferenceObject(Luks->File);
        Luks->File = NULL;
    }
    if (Luks->Notification) {
        Removal = Ext2AllocatePool(NonPagedPool, sizeof(EXT2_LUKS_REMOVAL), EXT2_LUKS_TAG);
        if (Removal) {
            Removal->Luks = Luks;       /* with the reference of the notification */
            ExInitializeWorkItem(&Removal->Item, Ext2LuksUnregister, Removal);
            ExQueueWorkItem(&Removal->Item, DelayedWorkQueue);
        }
    }
    return STATUS_SUCCESS;
}

/* the volume is locked, with what it contains */
static NTSTATUS
Ext2LuksRemove(PEXT2_LUKS_DEVICE Luks, BOOLEAN Force)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (!IsListEmpty(&Luks->Volumes))
        Status = Ext2LuksRemoveVolumes(Luks, Force);
    if (NT_SUCCESS(Status))
        Ext2LuksForget(Luks);
    return Status;
}

/* the driver is going to be unloaded */
VOID
Ext2LuksUnload(VOID)
{
    while (!IsListEmpty(&Ext2LuksList))
        Ext2LuksRemove(CONTAINING_RECORD(Ext2LuksList.Flink, EXT2_LUKS_DEVICE, Link), TRUE);
}

static WORKER_THREAD_ROUTINE Ext2LuksRemovalWorker;

static VOID
Ext2LuksRemovalWorker(PVOID Context)
{
    PEXT2_LUKS_REMOVAL  Removal = Context;
    PEXT2_LUKS_DEVICE   Luks = Removal->Luks;
    NTSTATUS            Status;

    KeWaitForSingleObject(&Ext2LuksCommand, Executive, KernelMode, FALSE, NULL);
    Status = Ext2LuksRemove(Luks, Removal->Done == NULL);
    KeSetEvent(&Ext2LuksCommand, IO_NO_INCREMENT, FALSE);
    if (Removal->Done) {
        *Removal->Status = Status;
        KeSetEvent(Removal->Done, IO_NO_INCREMENT, FALSE);
    }
    Ext2FreePool(Removal, EXT2_LUKS_TAG);
    Ext2LuksDereference(Luks);
}

static DRIVER_NOTIFICATION_CALLBACK_ROUTINE Ext2LuksNotified;

/* Windows only knows that the disk has the encrypted volume, not the logical ones: as
   for any volume, a removal is refused while files are open, except if the disk is
   already gone */
static NTSTATUS
Ext2LuksNotified(PVOID Notification, PVOID Context)
{
    PTARGET_DEVICE_REMOVAL_NOTIFICATION Event = Notification;
    PEXT2_LUKS_DEVICE                   Luks = Context;
    PEXT2_LUKS_REMOVAL                  Removal;
    KEVENT                              Done;
    BOOLEAN                             Query;
    NTSTATUS                            Status = STATUS_SUCCESS;

    Query = (BOOLEAN)IsEqualGUID(&Event->Event, &GUID_TARGET_DEVICE_QUERY_REMOVE);
    if (!Query && !IsEqualGUID(&Event->Event, &GUID_TARGET_DEVICE_REMOVE_COMPLETE))
        return STATUS_SUCCESS;

    Removal = Ext2AllocatePool(NonPagedPool, sizeof(EXT2_LUKS_REMOVAL), EXT2_LUKS_TAG);
    if (!Removal)
        return Query ? STATUS_INSUFFICIENT_RESOURCES : STATUS_SUCCESS;
    InterlockedIncrement(&Luks->References);
    KeInitializeEvent(&Done, NotificationEvent, FALSE);
    Removal->Luks = Luks;
    Removal->Done = Query ? &Done : NULL;
    Removal->Status = &Status;
    ExInitializeWorkItem(&Removal->Item, Ext2LuksRemovalWorker, Removal);
    ExQueueWorkItem(&Removal->Item, DelayedWorkQueue);
    if (Query)
        KeWaitForSingleObject(&Done, Executive, KernelMode, FALSE, NULL);
    return NT_SUCCESS(Status) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

/* it is only kept if it has an ext file system */
static NTSTATUS
Ext2LvCreate(PEXT2_LUKS_DEVICE Luks, PEXT2_LUKS_LV Lv, PEXT2_LUKS_SEGMENT Segment)
{
    EXT2_LUKS_NAME      Name;
    PEXT2_LV_DEVICE     Volume;
    PDEVICE_OBJECT      Device;
    PUCHAR              Buffer;
    ULONG               Number = (ULONG)InterlockedIncrement(&Ext2LuksNumber);
    ULONG               Size = Lv->Count * sizeof(EXT2_LUKS_SEGMENT);
    NTSTATUS            Status;

    RtlInitEmptyUnicodeString(&Name.Name, Name.Buffer, sizeof(Name.Buffer));
    Ext2LvVolumeName(&Name.Name, Number);
    Status = IoCreateDevice(Ext2Global->DiskdevObject->DriverObject, sizeof(EXT2_LV_DEVICE),
                            &Name.Name, FILE_DEVICE_DISK, FILE_DEVICE_SECURE_OPEN, FALSE,
                            &Device);
    if (!NT_SUCCESS(Status))
        return Status;

    Volume = Device->DeviceExtension;
    RtlZeroMemory(Volume, sizeof(EXT2_LV_DEVICE));
    Volume->Identifier.Type = EXT2LVD;
    Volume->Identifier.Size = sizeof(EXT2_LV_DEVICE);
    Volume->Luks = Luks;
    Volume->Device = Device;
    Volume->Number = Number;
    Volume->Resets = Luks->Resets;
    ExInitializeRundownProtection(&Volume->Use);
    RtlCopyMemory(Volume->Id, Lv->Id, sizeof(Volume->Id));
    Volume->Size = Lv->Size;
    Volume->Count = Lv->Count;
    Volume->Writable = Luks->Writable && !(Lv->Flags & EXT2_LUKS_READ_ONLY);

    Buffer = Ext2AllocatePool(NonPagedPool, PAGE_SIZE, EXT2_LUKS_TAG);
    Volume->Segment = Ext2AllocatePool(NonPagedPool, Size, EXT2_LUKS_TAG);
    if (!Buffer || !Volume->Segment) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto errorout;
    }
    RtlCopyMemory(Volume->Segment, Segment, Size);

    /* the sectors of the disk, on an invented geometry of the right size */
    Status = Ext2LuksIoControl(Luks->Device, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0,
                               &Volume->Geometry, sizeof(DISK_GEOMETRY));
    if (!NT_SUCCESS(Status))
        goto errorout;
    Volume->Geometry.MediaType = Luks->Removable ? RemovableMedia : FixedMedia;
    Volume->Geometry.TracksPerCylinder = 1;
    Volume->Geometry.SectorsPerTrack = PAGE_SIZE / Volume->Geometry.BytesPerSector;
    Volume->Geometry.Cylinders.QuadPart = Volume->Size / PAGE_SIZE;

    Device->StackSize = (CCHAR)(Luks->Device->StackSize + 1);
    Device->AlignmentRequirement = Luks->Device->AlignmentRequirement;
    Device->SectorSize = (USHORT)Volume->Geometry.BytesPerSector;
    SetFlag(Device->Flags, DO_DIRECT_IO);
    /* the file system then asks before each request if the media was changed */
    if (Luks->Removable)
        SetFlag(Device->Characteristics, FILE_REMOVABLE_MEDIA);

    Status = Ext2LuksRead(Device, 0, Buffer, PAGE_SIZE);
    if (!NT_SUCCESS(Status))
        goto errorout;
    if (*(PUSHORT)(Buffer + SUPER_BLOCK_OFFSET + 56) != EXT2_SUPER_MAGIC)
        Status = STATUS_UNRECOGNIZED_VOLUME;

errorout:
    if (Buffer) {
        RtlSecureZeroMemory(Buffer, PAGE_SIZE);
        Ext2FreePool(Buffer, EXT2_LUKS_TAG);
    }
    if (NT_SUCCESS(Status)) {
        InterlockedIncrement(&Luks->References);
        InsertTailList(&Luks->Volumes, &Volume->Link);
        ClearFlag(Device->Flags, DO_DEVICE_INITIALIZING);
    } else {
        if (Volume->Segment)
            Ext2FreePool(Volume->Segment, EXT2_LUKS_TAG);
        IoDeleteDevice(Device);
    }
    return Status;
}

/* the description comes from the program, it can contain anything */
static BOOLEAN
Ext2LuksCheckVolumes(PEXT2_LUKS Request, ULONG Size, ULONGLONG DataSize)
{
    PEXT2_LUKS_LV       Lv = (PEXT2_LUKS_LV)(Request + 1);
    PEXT2_LUKS_SEGMENT  Segment;
    ULONGLONG           Total;
    ULONG               i, j;

    if (!Request->Count || Request->Count > EXT2_LUKS_MAX_LV || !Request->Segments ||
        Request->Segments > EXT2_LUKS_MAX_SEGMENTS ||
        Size != Request->Count * sizeof(EXT2_LUKS_LV) +
                Request->Segments * sizeof(EXT2_LUKS_SEGMENT))
        return FALSE;

    Segment = (PEXT2_LUKS_SEGMENT)(Lv + Request->Count);
    for (i = 0; i < Request->Segments; i++) {
        if (!Segment[i].Size || (Segment[i].Offset | Segment[i].Size) & (PAGE_SIZE - 1) ||
            Segment[i].Offset > DataSize || Segment[i].Size > DataSize - Segment[i].Offset)
            return FALSE;
    }
    for (i = 0; i < Request->Count; i++) {
        if (!Lv[i].Count || Lv[i].First >= Request->Segments ||
            Lv[i].Count > Request->Segments - Lv[i].First)
            return FALSE;
        for (j = 0, Total = 0; j < Lv[i].Count; j++) {
            Total += Segment[Lv[i].First + j].Size;
            if (Total > (ULONGLONG)MAXLONGLONG)
                return FALSE;
        }
        if (Total != Lv[i].Size)
            return FALSE;
    }
    return TRUE;
}

/* Luks is in the list, or locked again if this fails or finds nothing */
static NTSTATUS
Ext2LuksAddVolumes(PEXT2_LUKS Request, PEXT2_LUKS_DEVICE Luks, PFILE_OBJECT VolumeFile)
{
    PEXT2_LUKS_LV       Lv = (PEXT2_LUKS_LV)(Request + 1);
    PEXT2_LUKS_SEGMENT  Segment = (PEXT2_LUKS_SEGMENT)(Lv + Request->Count);
    EXT2_LUKS_NAME      Name;
    PEXT2_LV_DEVICE     Volume;
    PDEVICE_OBJECT      MountManager;
    PFILE_OBJECT        File;
    PLIST_ENTRY         Entry;
    ULONG               i, Count = 0;
    NTSTATUS            Status;

    for (i = 0; i < Request->Count; i++) {
        Status = Ext2LvCreate(Luks, &Lv[i], Segment + Lv[i].First);
        if (NT_SUCCESS(Status))
            Count++;
        else if (Status != STATUS_UNRECOGNIZED_VOLUME)
            break;
        Status = STATUS_SUCCESS;
    }
    Request->Count = Count;

    if (NT_SUCCESS(Status) && Count) {
        InterlockedIncrement(&Luks->References);
        Status = IoRegisterPlugPlayNotification(EventCategoryTargetDeviceChange, 0, VolumeFile,
                                                Ext2Global->DiskdevObject->DriverObject,
                                                Ext2LuksNotified, Luks, &Luks->Notification);
        if (NT_SUCCESS(Status)) {
            ObReferenceObject(VolumeFile);
            Luks->File = VolumeFile;
        } else {
            Luks->Notification = NULL;
            Ext2LuksDereference(Luks);
        }
    }
    if (!NT_SUCCESS(Status) || !Count) {
        Ext2LuksRemove(Luks, TRUE);
        return Status;
    }

    MountManager = Ext2LuksMountManager(&File);
    if (MountManager) {
        for (Entry = Luks->Volumes.Flink; Entry != &Luks->Volumes; Entry = Entry->Flink) {
            Volume = CONTAINING_RECORD(Entry, EXT2_LV_DEVICE, Link);
            RtlInitEmptyUnicodeString(&Name.Name, Name.Buffer, sizeof(Name.Buffer));
            Ext2LvVolumeName(&Name.Name, Volume->Number);
            Ext2LuksGiveLetter(MountManager, &Name.Name);
        }
        ObDereferenceObject(File);
    }
    Request->State = EXT2_LUKS_UNLOCKED;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ext2LuksOwner(PEXT2_LUKS Request)
{
    PLIST_ENTRY Entry, Entry2;

    /* only the commands change these lists, one at a time */
    for (Entry = Ext2LuksList.Flink; Entry != &Ext2LuksList; Entry = Entry->Flink) {
        PEXT2_LUKS_DEVICE Luks = CONTAINING_RECORD(Entry, EXT2_LUKS_DEVICE, Link);

        for (Entry2 = Luks->Volumes.Flink; Entry2 != &Luks->Volumes; Entry2 = Entry2->Flink) {
            if (CONTAINING_RECORD(Entry2, EXT2_LV_DEVICE, Link)->Number == Request->Volume) {
                Request->Volume = Luks->Volume;
                Request->State = EXT2_LUKS_UNLOCKED;
                return STATUS_SUCCESS;
            }
        }
    }
    return STATUS_NO_SUCH_DEVICE;
}

/* LUKS1, LUKS2, or LUKS2 whose first header is damaged */
static BOOLEAN
Ext2LuksIsHeader(PDEVICE_OBJECT Device, ULONGLONG Size, PUCHAR Buffer, PNTSTATUS Status)
{
    ULONG Offset;

    /* FALSE without an error only if everything was read */
    *Status = Ext2LuksRead(Device, 0, Buffer, PAGE_SIZE);
    if (!NT_SUCCESS(*Status))
        return FALSE;
    if (RtlEqualMemory(Buffer, "LUKS\xba\xbe", 6))
        return TRUE;

    for (Offset = 0x4000; Offset <= 0x400000 && Offset + PAGE_SIZE <= Size; Offset *= 2) {
        *Status = Ext2LuksRead(Device, Offset, Buffer, PAGE_SIZE);
        if (!NT_SUCCESS(*Status))
            return FALSE;
        if (RtlEqualMemory(Buffer, "SKUL\xba\xbe", 6) && Buffer[6] == 0 && Buffer[7] == 2) {
            *Status = Ext2LuksRead(Device, 0, Buffer, PAGE_SIZE);
            return NT_SUCCESS(*Status);
        }
    }
    return FALSE;
}

/* what the decrypted volume contains, to tell it: only ext is kept */
static NTSTATUS
Ext2LuksContent(PEXT2_LUKS_DEVICE Luks, PULONG Content)
{
    PUCHAR      Buffer;
    ULONG       i;
    NTSTATUS    Status;

    *Content = EXT2_LUKS_CONTENT_UNKNOWN;
    Buffer = Ext2AllocatePool(NonPagedPool, PAGE_SIZE, EXT2_LUKS_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = Ext2LuksRead(Luks->Device, 0, Buffer, PAGE_SIZE);
    if (NT_SUCCESS(Status)) {
        if (*(PUSHORT)(Buffer + SUPER_BLOCK_OFFSET + 56) == EXT2_SUPER_MAGIC)
            *Content = EXT2_LUKS_CONTENT_EXT;
        else if (RtlEqualMemory(Buffer, "XFSB", 4))
            *Content = EXT2_LUKS_CONTENT_XFS;
        else if (RtlEqualMemory(Buffer + 3, "NTFS    ", 8))
            *Content = EXT2_LUKS_CONTENT_NTFS;
        else for (i = 0; i < 2048; i += 512) {
            if (RtlEqualMemory(Buffer + i, "LABELONE", 8))
                *Content = EXT2_LUKS_CONTENT_LVM;
        }
        if (*Content == EXT2_LUKS_CONTENT_UNKNOWN &&
            NT_SUCCESS(Ext2LuksRead(Luks->Device, 64 * 1024, Buffer, PAGE_SIZE))) {
            if (RtlEqualMemory(Buffer + 64, "_BHRfS_M", 8))
                *Content = EXT2_LUKS_CONTENT_BTRFS;
            else if (RtlEqualMemory(Buffer + 52, "ReIsEr", 6))
                *Content = EXT2_LUKS_CONTENT_REISERFS;
        }
    }

    RtlSecureZeroMemory(Buffer, PAGE_SIZE);
    Ext2FreePool(Buffer, EXT2_LUKS_TAG);
    return Status;
}

static NTSTATUS
Ext2LuksUnlock(PEXT2_LUKS Request, ULONG InSize, PFILE_OBJECT VolumeFile,
               PDEVICE_OBJECT LowerDevice, ULONGLONG VolumeSize, PUCHAR Header)
{
    EXT2_LUKS_NAME      Name;
    PEXT2_LUKS_DEVICE   Luks;
    PDEVICE_OBJECT      MountManager;
    PFILE_OBJECT        File;
    HANDLE              Handle;
    ULONG               Wanted = Request->Command == EXT2_LUKS_UNLOCK ?
                                 EXT2_LUKS_CONTENT_EXT : EXT2_LUKS_CONTENT_LVM;
    KIRQL               Irql;
    NTSTATUS            Status;

    if ((Request->KeySize != 32 && Request->KeySize != 64) ||
        (Request->SectorSize != 512 && Request->SectorSize != 1024 &&
         Request->SectorSize != 2048 && Request->SectorSize != 4096) ||
        Request->Offset < EXT2_LUKS_HEADER || Request->Offset % 512 ||
        Request->Offset >= VolumeSize || VolumeSize - Request->Offset < 128 * 1024 ||
        Request->Size > VolumeSize - Request->Offset || Request->Size % Request->SectorSize ||
        (Request->Size && Request->Size < 128 * 1024))
        return STATUS_INVALID_PARAMETER;

    if (Wanted == EXT2_LUKS_CONTENT_LVM && !Ext2LuksCheckVolumes(Request, InSize,
            Request->Size ? Request->Size : VolumeSize - Request->Offset))
        return STATUS_INVALID_PARAMETER;

    Status = Ext2LuksCreate(Request, VolumeFile->DeviceObject, LowerDevice, VolumeSize, Header, &Luks);
    RtlSecureZeroMemory(Request->Key, sizeof(Request->Key));
    if (!NT_SUCCESS(Status))
        return Status;

    /* nothing is kept if it isn't for this driver */
    Status = Ext2LuksContent(Luks, &Request->Content);
    if (!NT_SUCCESS(Status) || Request->Content != Wanted) {
        Ext2LuksDereference(Luks);
        return Status;
    }

    InterlockedIncrement(&Luks->References);        /* for this function */
    KeAcquireSpinLock(&Ext2LuksLock, &Irql);
    InsertTailList(&Ext2LuksList, &Luks->Link);
    Luks->Linked = TRUE;
    KeReleaseSpinLock(&Ext2LuksLock, Irql);

    if (Wanted == EXT2_LUKS_CONTENT_LVM) {
        Status = Ext2LuksAddVolumes(Request, Luks, VolumeFile);
        Ext2LuksDereference(Luks);
        return Status;
    }

    /* Windows had mounted it as a volume without file system: do it again */
    Handle = Ext2LuksOpenVolume(Request->Volume, FALSE, &Status);
    if (Handle) {
        if (!Luks->Mounted) {
            Ext2LuksFsControl(Handle, FSCTL_LOCK_VOLUME);
            Status = Ext2LuksFsControl(Handle, FSCTL_DISMOUNT_VOLUME);
        }
        ZwClose(Handle);
    }
    if (NT_SUCCESS(Status)) {
        Handle = Ext2LuksOpenVolume(Request->Volume, TRUE, &Status);
        if (Handle)
            ZwClose(Handle);
    }
    if (NT_SUCCESS(Status) && !Luks->Mounted)
        Status = STATUS_UNRECOGNIZED_VOLUME;

    if (NT_SUCCESS(Status)) {
        MountManager = Ext2LuksMountManager(&File);
        if (MountManager) {
            Ext2LuksVolumeName(&Name, Request->Volume, FALSE);
            Luks->Letter = Ext2LuksGiveLetter(MountManager, &Name.Name);
            ObDereferenceObject(File);
        }
        Request->State = EXT2_LUKS_UNLOCKED;
    } else {
        Ext2LuksForget(Luks);
    }
    Ext2LuksDereference(Luks);
    return Status;
}

static NTSTATUS
Ext2LuksRelock(PEXT2_LUKS Request, PEXT2_LUKS_DEVICE Luks)
{
    EXT2_LUKS_NAME  Name;
    PDEVICE_OBJECT  MountManager;
    PFILE_OBJECT    File;
    HANDLE          Handle;
    BOOLEAN         Force = (Request->Flags & EXT2_LUKS_FORCE) != 0;
    NTSTATUS        Status;

    if (!IsListEmpty(&Luks->Volumes)) {
        Status = Ext2LuksRemove(Luks, Force);
        if (NT_SUCCESS(Status))
            Request->State = EXT2_LUKS_LOCKED;
        return Status;
    }

    Handle = Ext2LuksOpenVolume(Request->Volume, FALSE, &Status);
    if (Handle) {
        Status = Ext2LuksLockVolume(Handle);
        if (!NT_SUCCESS(Status) && !Force) {
            ZwClose(Handle);
            return STATUS_SHARING_VIOLATION;
        }
    }

    /* without a letter, a click on it doesn't make Windows offer to format it */
    if (Luks->Letter) {
        MountManager = Ext2LuksMountManager(&File);
        if (MountManager) {
            Ext2LuksVolumeName(&Name, Request->Volume, FALSE);
            Ext2LuksLetter(MountManager, &Name.Name, TRUE);
            ObDereferenceObject(File);
        }
    }

    /* the file system still writes when it is dismounted, but it isn't mounted again */
    if (Ext2LuksUnlink(Luks)) {
        if (Handle)
            Ext2LuksFsControl(Handle, FSCTL_DISMOUNT_VOLUME);
        Ext2LuksClose(Luks);
        Ext2LuksDereference(Luks);
    }
    if (Handle)
        ZwClose(Handle);
    Request->State = EXT2_LUKS_LOCKED;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ext2LuksReadHeader(PEXT2_LUKS Request, PDEVICE_OBJECT Device, PUCHAR Data, ULONG Size,
                   ULONGLONG VolumeSize, PULONG Returned)
{
    ULONGLONG   Start = Request->Offset & ~(ULONGLONG)(PAGE_SIZE - 1);
    ULONGLONG   End;
    PUCHAR      Buffer;
    NTSTATUS    Status;

    /* the header and the key slots, not the data: only a program with the rights of an
       administrator can read the disk itself */
    if (!Size || Size > EXT2_LUKS_MAX_READ || Request->Offset > EXT2_LUKS_MAX_HEADER ||
        Request->Offset + Size > min(VolumeSize, EXT2_LUKS_MAX_HEADER))
        return STATUS_INVALID_PARAMETER;
    End = (Request->Offset + Size + PAGE_SIZE - 1) & ~(ULONGLONG)(PAGE_SIZE - 1);

    Buffer = Ext2AllocatePool(NonPagedPool, (ULONG)(End - Start), EXT2_LUKS_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = Ext2LuksRead(Device, Start, Buffer, (ULONG)(End - Start));
    if (NT_SUCCESS(Status)) {
        RtlCopyMemory(Data, Buffer + (ULONG)(Request->Offset - Start), Size);
        *Returned = Size;
    }
    Ext2FreePool(Buffer, EXT2_LUKS_TAG);
    return Status;
}

static WORKER_THREAD_ROUTINE Ext2LuksWorker;

/* in a thread of the system, which has no file system request in progress */
static VOID
Ext2LuksWorker(PVOID Context)
{
    PEXT2_LUKS_WORK         Work = Context;
    PEXT2_LUKS              Request = Work->Request;
    PEXT2_LUKS_DEVICE       Luks = NULL;
    EXT2_LUKS_NAME          Name;
    GET_LENGTH_INFORMATION  Length = { 0 };
    PDEVICE_OBJECT          Device, LowerDevice = NULL;
    PFILE_OBJECT            File = NULL;
    PUCHAR                  Header = NULL;
    BOOLEAN                 IsLuks;
    NTSTATUS                Status;

    KeWaitForSingleObject(&Ext2LuksCommand, Executive, KernelMode, FALSE, NULL);
    Request->State = EXT2_LUKS_NONE;
    Request->Content = EXT2_LUKS_CONTENT_UNKNOWN;
    if (Request->Command == EXT2_LUKS_OWNER) {
        Status = Ext2LuksOwner(Request);
        goto errorout;
    }

    /* with this right only, it doesn't mount the volume */
    Ext2LuksVolumeName(&Name, Request->Volume, FALSE);
    Status = IoGetDeviceObjectPointer(&Name.Name, FILE_READ_ATTRIBUTES, &File, &Device);
    if (!NT_SUCCESS(Status)) {
        File = NULL;
        goto errorout;
    }
    LowerDevice = IoGetAttachedDeviceReference(File->DeviceObject);
    Status = Ext2LuksIoControl(LowerDevice, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0,
                               &Length, sizeof(Length));
    if (!NT_SUCCESS(Status))
        goto errorout;

    Header = Ext2AllocatePool(NonPagedPool, PAGE_SIZE, EXT2_LUKS_TAG);
    if (!Header) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto errorout;
    }
    IsLuks = Ext2LuksIsHeader(LowerDevice, Length.Length.QuadPart, Header, &Status);
    if (!NT_SUCCESS(Status))
        goto errorout;

    Luks = Ext2LuksFind(File->DeviceObject);
    Status = Luks ? Ext2LuksIsSame(Luks) : STATUS_SUCCESS;
    if (Status == STATUS_WRONG_VOLUME) {
        Ext2LuksRemove(Luks, TRUE);
        Ext2LuksDereference(Luks);
        Luks = NULL;
        Status = STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(Status))
        goto errorout;
    if (IsLuks)
        Request->State = Luks ? EXT2_LUKS_UNLOCKED : EXT2_LUKS_LOCKED;

    switch (Request->Command) {
    case EXT2_LUKS_QUERY:
        Request->Size = Length.Length.QuadPart;
        break;
    case EXT2_LUKS_READ:
        Status = !IsLuks ? STATUS_UNRECOGNIZED_VOLUME :
                 Ext2LuksReadHeader(Request, LowerDevice, Work->Data, Work->DataSize,
                                    Length.Length.QuadPart, &Work->Returned);
        break;
    case EXT2_LUKS_UNLOCK:
    case EXT2_LUKS_UNLOCK_LVM:
        if (!IsLuks)
            Status = STATUS_UNRECOGNIZED_VOLUME;
        else if (!Luks)
            Status = Ext2LuksUnlock(Request, Work->InSize, File, LowerDevice,
                                    Length.Length.QuadPart, Header);
        else
            Request->Content = IsListEmpty(&Luks->Volumes) ? EXT2_LUKS_CONTENT_EXT :
                                                             EXT2_LUKS_CONTENT_LVM;
        break;
    case EXT2_LUKS_LOCK:
        if (Luks)
            Status = Ext2LuksRelock(Request, Luks);
        break;
    default:
        Status = STATUS_INVALID_PARAMETER;
    }

errorout:
    if (Luks)
        Ext2LuksDereference(Luks);
    if (Header)
        Ext2FreePool(Header, EXT2_LUKS_TAG);
    if (LowerDevice)
        ObDereferenceObject(LowerDevice);
    if (File)
        ObDereferenceObject(File);
    RtlSecureZeroMemory(Request->Key, sizeof(Request->Key));
    Work->Status = Status;
    KeSetEvent(&Ext2LuksCommand, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&Work->Done, IO_NO_INCREMENT, FALSE);
}

/* IOCTL_APP_LUKS */
NTSTATUS
Ext2LuksControl(IN PEXT2_IRP_CONTEXT IrpContext)
{
    PIRP                Irp = IrpContext->Irp;
    PIO_STACK_LOCATION  IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PEXT2_LUKS          Request = Irp->AssociatedIrp.SystemBuffer;
    ULONG               Size = IrpSp->Parameters.DeviceIoControl.OutputBufferLength;
    EXT2_LUKS_WORK      Work;
    NTSTATUS            Status = STATUS_INVALID_PARAMETER;

    if (IsExt2FsDevice(IrpContext->DeviceObject) && Request && Size >= sizeof(EXT2_LUKS) &&
        IrpSp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(EXT2_LUKS) &&
        Request->Magic == EXT2_LUKS_MAGIC) {

        RtlZeroMemory(&Work, sizeof(Work));
        Work.Request = Request;
        Work.Data = (PUCHAR)(Request + 1);
        Work.DataSize = Size - sizeof(EXT2_LUKS);
        Work.InSize = IrpSp->Parameters.DeviceIoControl.InputBufferLength - sizeof(EXT2_LUKS);
        KeInitializeEvent(&Work.Done, NotificationEvent, FALSE);
        ExInitializeWorkItem(&Work.Item, Ext2LuksWorker, &Work);
        ExQueueWorkItem(&Work.Item, DelayedWorkQueue);
        KeWaitForSingleObject(&Work.Done, Executive, KernelMode, FALSE, NULL);

        Status = Work.Status;
        if (NT_SUCCESS(Status))
            Irp->IoStatus.Information = sizeof(EXT2_LUKS) + Work.Returned;
    }

    Ext2CompleteIrpContext(IrpContext, Status);
    return Status;
}
