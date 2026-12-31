/*
 * COPYRIGHT:        See COPYRIGHT.TXT
 * PROJECT:          Ext2 File System Driver for WinNT/2K/XP
 * FILE:             luks.c
 * PURPOSE:          Volumes encrypted by Linux (LUKS), read-only. The header and the
 *                   passphrase are handled by the program that asks for it: only the
 *                   key of the volume comes here. An unlocked volume has a device
 *                   object of its own, whose sectors are decrypted, that stands
 *                   between the file system and the volume of Windows.
 *                   The keys are only kept in nonpaged memory, nothing is written on
 *                   a disk, in the registry or in the debug output.
 */

/* INCLUDES *****************************************************************/

#include "ext2fs.h"
#include "ext2crypt.h"
#include <mountmgr.h>
#include <mountdev.h>
#include <ntddvol.h>

/* GLOBALS ***************************************************************/

extern PEXT2_GLOBAL Ext2Global;

#define EXT2_LUKS_TAG           'KL2E'
#define EXT2_LUKS_CHUNK         (64 * 1024)
#define EXT2_LUKS_THREADS       4
#define EXT2_LUKS_HEADER        512
#define EXT2_LUKS_MAX_READ      (1024 * 1024)
#define EXT2_LUKS_MAX_HEADER    (144 * 1024 * 1024)     /* the largest of cryptsetup */

/* the keys of a thread, that can't be shared */
typedef struct _EXT2_LUKS_THREAD {
    PEXT2_LUKS_DEVICE   Luks;
    PVOID               Thread;
    PULONGLONG          Mask;           /* EXT2_LUKS_CHUNK bytes */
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

typedef struct _EXT2_LUKS_WORK {
    WORK_QUEUE_ITEM     Item;
    KEVENT              Done;
    PEXT2_LUKS          Request;
    PUCHAR              Data;
    ULONG               DataSize;
    ULONG               Returned;
    NTSTATUS            Status;
} EXT2_LUKS_WORK, *PEXT2_LUKS_WORK;

static LIST_ENTRY       Ext2LuksList;
static KSPIN_LOCK       Ext2LuksLock;
static KEVENT           Ext2LuksCommand;        /* one at a time */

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

    return !IsExt2FsDevice(DeviceObject) && Luks && Luks->Identifier.Type == EXT2LUK;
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
Ext2LuksRead(PDEVICE_OBJECT Device, ULONGLONG Offset, PVOID Buffer, ULONG Size)
{
    IO_STATUS_BLOCK IoStatus = { 0 };
    LARGE_INTEGER   Start;
    KEVENT          Event;
    PIRP            Irp;
    NTSTATUS        Status;

    Start.QuadPart = (LONGLONG)Offset;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_READ, Device, Buffer, Size, &Start,
                                       &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    SetFlag(IoGetNextIrpStackLocation(Irp)->Flags, SL_OVERRIDE_VERIFY_VOLUME);

    Status = Ext2LuksWaitIrp(Device, Irp, &Event, &IoStatus);
    if (NT_SUCCESS(Status) && IoStatus.Information != Size)
        Status = STATUS_END_OF_FILE;
    return Status;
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

/* decryption ****************************************************************/

/* AES-XTS of consecutive sectors. The masks of the first blocks are the encrypted
   numbers of the sectors, each other one is the one before multiplied by x */
static NTSTATUS
Ext2LuksDecrypt(PEXT2_LUKS_THREAD Thread, ULONGLONG Offset, PUCHAR Data, ULONG Size)
{
    PEXT2_LUKS_DEVICE   Luks = Thread->Luks;
    PULONGLONG          Mask = Thread->Mask, Block;
    ULONG               Part, Count, Words = Luks->SectorSize / 8, i, j;
    ULONGLONG           Number;
    NTSTATUS            Status = STATUS_SUCCESS;

    if (!ExAcquireRundownProtection(&Luks->KeyUse))
        return STATUS_NO_SUCH_DEVICE;

    while (Size && NT_SUCCESS(Status)) {

        Part = min(Size, EXT2_LUKS_CHUNK);
        Count = Part / Luks->SectorSize;
        Number = Luks->Tweak + Offset / 512;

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

        for (i = 0; i < Part / 8; i++)
            ((ULONGLONG UNALIGNED *)Data)[i] ^= Mask[i];
        if (fscrypt_aes_ecb(&Thread->Data, Data, Part, 0))
            Status = STATUS_DECRYPTION_FAILED;
        for (i = 0; i < Part / 8; i++)
            ((ULONGLONG UNALIGNED *)Data)[i] ^= Mask[i];

        Data += Part;
        Offset += Part;
        Size -= Part;
    }

    ExReleaseRundownProtection(&Luks->KeyUse);
    return Status;
}

/* a request that begins or ends inside a sector of the encryption, which can be larger
   than the ones of the disk */
static NTSTATUS
Ext2LuksReadPart(PEXT2_LUKS_THREAD Thread, ULONGLONG Offset, PUCHAR Data, ULONG Size)
{
    PEXT2_LUKS_DEVICE   Luks = Thread->Luks;
    ULONGLONG           Start;
    ULONG               Skip, Part, Length;
    PUCHAR              Buffer;
    NTSTATUS            Status = STATUS_SUCCESS;

    Buffer = Ext2AllocatePool(NonPagedPool, EXT2_LUKS_CHUNK, EXT2_LUKS_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Size && NT_SUCCESS(Status)) {
        Skip = (ULONG)(Offset % Luks->SectorSize);
        Start = Offset - Skip;
        Part = min(Size, EXT2_LUKS_CHUNK - Skip);
        Length = (Skip + Part + Luks->SectorSize - 1) / Luks->SectorSize * Luks->SectorSize;

        Status = Ext2LuksRead(Luks->LowerDevice, Luks->Offset + Start, Buffer, Length);
        if (NT_SUCCESS(Status))
            Status = Ext2LuksDecrypt(Thread, Start, Buffer, Length);
        if (NT_SUCCESS(Status))
            RtlCopyMemory(Data, Buffer + Skip, Part);
        Data += Part;
        Offset += Part;
        Size -= Part;
    }

    RtlSecureZeroMemory(Buffer, EXT2_LUKS_CHUNK);
    Ext2FreePool(Buffer, EXT2_LUKS_TAG);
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
        else if (Irp->Tail.Overlay.DriverContext[0])
            Status = Ext2LuksDecrypt(Thread, IrpSp->Parameters.Read.ByteOffset.QuadPart,
                                     Data, Size);
        else
            Status = Ext2LuksReadPart(Thread, IrpSp->Parameters.Read.ByteOffset.QuadPart,
                                      Data, Size);

        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = NT_SUCCESS(Status) ? Size : 0;
        IoCompleteRequest(Irp, IO_DISK_INCREMENT);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Decrypted: DriverContext[0], if the data was already read by the disk */
static VOID
Ext2LuksQueue(PEXT2_LUKS_DEVICE Luks, PIRP Irp, BOOLEAN Decrypt)
{
    Irp->Tail.Overlay.DriverContext[0] = Decrypt ? Luks : NULL;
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
    ObDereferenceObject(Luks->LowerDevice);
    Luks->Identifier.Type = 0;
    IoDeleteDevice(Device);
}

/* the volume is locked again: its key is erased, and it isn't used for another mount.
   Called when it is asked, or when the disk is removed */
VOID
Ext2LuksForget(PEXT2_LUKS_DEVICE Luks)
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

    if (Linked) {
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

/* is it still the same volume? Another card can be in the reader */
static BOOLEAN
Ext2LuksIsSame(PEXT2_LUKS_DEVICE Luks)
{
    BOOLEAN Same = TRUE;
    PUCHAR  Buffer;

    Buffer = Ext2AllocatePool(NonPagedPool, PAGE_SIZE, EXT2_LUKS_TAG);
    if (Buffer) {
        Same = NT_SUCCESS(Ext2LuksRead(Luks->LowerDevice, 0, Buffer, PAGE_SIZE)) &&
               RtlEqualMemory(Buffer, Luks->Header, EXT2_LUKS_HEADER);
        Ext2FreePool(Buffer, EXT2_LUKS_TAG);
    }
    return Same;
}

/* for a mount: with a reference, that the volume keeps in Vcb->Luks */
PEXT2_LUKS_DEVICE
Ext2LuksGetDevice(PDEVICE_OBJECT RealDevice, PDEVICE_OBJECT *TargetDevice)
{
    PEXT2_LUKS_DEVICE Luks = Ext2LuksFind(RealDevice);

    if (Luks && !Ext2LuksIsSame(Luks)) {
        Ext2LuksForget(Luks);
        Ext2LuksDereference(Luks);
        Luks = NULL;
    }
    if (Luks)
        *TargetDevice = Luks->Device;
    return Luks;
}

VOID
Ext2LuksMounted(PEXT2_LUKS_DEVICE Luks)
{
    Luks->Mounted = TRUE;
}

/* the driver is going to be unloaded */
VOID
Ext2LuksUnload(VOID)
{
    while (!IsListEmpty(&Ext2LuksList))
        Ext2LuksForget(CONTAINING_RECORD(Ext2LuksList.Flink, EXT2_LUKS_DEVICE, Link));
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
    RtlCopyMemory(Luks->Header, Header, EXT2_LUKS_HEADER);
    ExInitializeRundownProtection(&Luks->KeyUse);
    KeInitializeSpinLock(&Luks->Lock);
    InitializeListHead(&Luks->Queue);
    KeInitializeSemaphore(&Luks->Ready, 0, MAXLONG);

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
        Ext2LuksQueue(Luks, Irp, TRUE);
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
Ext2LuksDispatchRead(PEXT2_LUKS_DEVICE Luks, PIRP Irp)
{
    PIO_STACK_LOCATION  IrpSp = IoGetCurrentIrpStackLocation(Irp), Next;
    ULONGLONG           Offset = (ULONGLONG)IrpSp->Parameters.Read.ByteOffset.QuadPart;
    ULONG               Length = IrpSp->Parameters.Read.Length;

    if (Luks->Closed)
        return Ext2LuksComplete(Irp, STATUS_NO_SUCH_DEVICE);
    if (!Length)
        return Ext2LuksComplete(Irp, STATUS_SUCCESS);
    if (Offset > Luks->Size || Length > Luks->Size - Offset || !Irp->MdlAddress)
        return Ext2LuksComplete(Irp, STATUS_INVALID_PARAMETER);

    IoMarkIrpPending(Irp);
    if ((Offset | Length) & (Luks->SectorSize - 1)) {
        Ext2LuksQueue(Luks, Irp, FALSE);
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

static NTSTATUS
Ext2LuksDispatchControl(PEXT2_LUKS_DEVICE Luks, PIRP Irp)
{
    ULONG Code = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode;
    ULONG Type = DEVICE_TYPE_FROM_CTL_CODE(Code);

    switch (Code) {
    case IOCTL_DISK_IS_WRITABLE:
        return Ext2LuksComplete(Irp, STATUS_MEDIA_WRITE_PROTECTED);
    case IOCTL_DISK_GET_LENGTH_INFO:
    case IOCTL_DISK_GET_PARTITION_INFO:
    case IOCTL_DISK_GET_PARTITION_INFO_EX:
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, Ext2LuksSizeDone, Luks, TRUE, TRUE, TRUE);
        return IoCallDriver(Luks->LowerDevice, Irp);
    }

    /* what can change the disk (TRIM, commands of the disk itself...) needs the right to
       write. The managers of the volumes and of the letters also ask for it */
    if (((Code >> 14) & FILE_WRITE_ACCESS) && Type != IOCTL_VOLUME_BASE &&
        Type != MOUNTDEVCONTROLTYPE)
        return Ext2LuksComplete(Irp, STATUS_MEDIA_WRITE_PROTECTED);

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Luks->LowerDevice, Irp);
}

NTSTATUS
Ext2LuksDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PEXT2_LUKS_DEVICE Luks = DeviceObject->DeviceExtension;

    switch (IoGetCurrentIrpStackLocation(Irp)->MajorFunction) {
    case IRP_MJ_READ:
        return Ext2LuksDispatchRead(Luks, Irp);
    case IRP_MJ_WRITE:
        return Ext2LuksComplete(Irp, STATUS_MEDIA_WRITE_PROTECTED);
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
Ext2LuksVolumeName(PEXT2_LUKS_NAME Name, ULONG Volume, BOOLEAN Root)
{
    WCHAR           Digits[12];
    UNICODE_STRING  Number;

    Name->Name.Buffer = Name->Buffer;
    Name->Name.Length = 0;
    Name->Name.MaximumLength = sizeof(Name->Buffer);
    Number.Buffer = Digits;
    Number.Length = 0;
    Number.MaximumLength = sizeof(Digits);
    RtlIntegerToUnicodeString(Volume, 10, &Number);
    RtlAppendUnicodeToString(&Name->Name, L"\\Device\\HarddiskVolume");
    RtlAppendUnicodeStringToString(&Name->Name, &Number);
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
   was told not to give one, take the first that is free: it was asked to open it */
static VOID
Ext2LuksGiveLetter(PEXT2_LUKS_DEVICE Luks, PDEVICE_OBJECT MountManager, PUNICODE_STRING Volume)
{
    PMOUNTMGR_CREATE_POINT_INPUT    Point;
    PMOUNTMGR_TARGET_NAME           Target;
    WCHAR                           Link[] = L"\\DosDevices\\D:";
    ULONG                           LinkSize = sizeof(Link) - sizeof(WCHAR), Size;

    if (Ext2LuksLetter(MountManager, Volume, FALSE))
        return;

    Size = sizeof(MOUNTMGR_CREATE_POINT_INPUT) + LinkSize + Volume->Length;
    Point = Ext2AllocatePool(PagedPool, Size, EXT2_LUKS_TAG);
    if (!Point)
        return;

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
    Luks->Letter = TRUE;
}

/* commands ******************************************************************/

static HANDLE
Ext2LuksOpenVolume(ULONG Volume, BOOLEAN Root, NTSTATUS *Status)
{
    EXT2_LUKS_NAME      Name;
    OBJECT_ATTRIBUTES   Attributes;
    IO_STATUS_BLOCK     IoStatus;
    HANDLE              Handle = NULL;

    Ext2LuksVolumeName(&Name, Volume, Root);
    InitializeObjectAttributes(&Attributes, &Name.Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    *Status = ZwCreateFile(&Handle, (Root ? FILE_LIST_DIRECTORY : FILE_READ_DATA) | SYNCHRONIZE,
                           &Attributes, &IoStatus, NULL, 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                           FILE_SYNCHRONOUS_IO_NONALERT | (Root ? FILE_DIRECTORY_FILE : 0),
                           NULL, 0);
    return NT_SUCCESS(*Status) ? Handle : NULL;
}

static NTSTATUS
Ext2LuksFsControl(HANDLE Handle, ULONG Code)
{
    IO_STATUS_BLOCK IoStatus;

    return ZwFsControlFile(Handle, NULL, NULL, NULL, &IoStatus, Code, NULL, 0, NULL, 0);
}

/* LUKS1, LUKS2, or LUKS2 whose first header is damaged */
static BOOLEAN
Ext2LuksIsHeader(PDEVICE_OBJECT Device, ULONGLONG Size, PUCHAR Buffer, PNTSTATUS Status)
{
    ULONG Offset;

    *Status = Ext2LuksRead(Device, 0, Buffer, PAGE_SIZE);
    if (!NT_SUCCESS(*Status))
        return FALSE;
    if (RtlEqualMemory(Buffer, "LUKS\xba\xbe", 6))
        return TRUE;

    for (Offset = 0x4000; Offset <= 0x400000 && Offset < Size; Offset *= 2) {
        if (!NT_SUCCESS(Ext2LuksRead(Device, Offset, Buffer, PAGE_SIZE)))
            break;
        if (RtlEqualMemory(Buffer, "SKUL\xba\xbe", 6) && Buffer[6] == 0 && Buffer[7] == 2)
            return NT_SUCCESS(Ext2LuksRead(Device, 0, Buffer, PAGE_SIZE));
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
Ext2LuksUnlock(PEXT2_LUKS Request, PDEVICE_OBJECT RealDevice, PDEVICE_OBJECT LowerDevice,
               ULONGLONG VolumeSize, PUCHAR Header)
{
    EXT2_LUKS_NAME      Name;
    PEXT2_LUKS_DEVICE   Luks;
    PDEVICE_OBJECT      MountManager;
    PFILE_OBJECT        File;
<<<<<<< Updated upstream
    HANDLE              Handle;
=======
    HANDLE              Handle = NULL;
    ULONG               Wanted = Request->Command == EXT2_LUKS_UNLOCK ?
                                 EXT2_LUKS_CONTENT_EXT : EXT2_LUKS_CONTENT_LVM;
>>>>>>> Stashed changes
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

    Status = Ext2LuksCreate(Request, RealDevice, LowerDevice, VolumeSize, Header, &Luks);
    RtlSecureZeroMemory(Request->Key, sizeof(Request->Key));
    if (!NT_SUCCESS(Status))
        return Status;

    /* nothing is kept if it isn't for this driver */
    Status = Ext2LuksContent(Luks, &Request->Content);
    if (!NT_SUCCESS(Status) || Request->Content != EXT2_LUKS_CONTENT_EXT) {
        Ext2LuksDereference(Luks);
        return Status;
    }

    InterlockedIncrement(&Luks->References);        /* for this function */
    KeAcquireSpinLock(&Ext2LuksLock, &Irql);
    InsertTailList(&Ext2LuksList, &Luks->Link);
    Luks->Linked = TRUE;
    KeReleaseSpinLock(&Ext2LuksLock, Irql);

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
        RtlInitUnicodeString(&Name.Name, MOUNTMGR_DEVICE_NAME);
        if (NT_SUCCESS(IoGetDeviceObjectPointer(&Name.Name, FILE_READ_ATTRIBUTES, &File,
                                                &MountManager))) {
            Ext2LuksVolumeName(&Name, Request->Volume, FALSE);
            Ext2LuksGiveLetter(Luks, MountManager, &Name.Name);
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
    LARGE_INTEGER   Wait;
    ULONG           i;
    NTSTATUS        Status;

    Handle = Ext2LuksOpenVolume(Request->Volume, FALSE, &Status);
    if (Handle) {
        /* the Explorer closes what it has when it is told of the attempt */
        for (i = 0; i < 10; i++) {
            Status = Ext2LuksFsControl(Handle, FSCTL_LOCK_VOLUME);
            if (NT_SUCCESS(Status))
                break;
            Wait.QuadPart = (LONGLONG)-200 * 1000 * 10;     /* 0.2 second */
            KeDelayExecutionThread(KernelMode, FALSE, &Wait);
        }
        if (!NT_SUCCESS(Status) && !(Request->Flags & EXT2_LUKS_FORCE)) {
            ZwClose(Handle);
            return STATUS_SHARING_VIOLATION;
        }
    }

    /* without a letter, a click on it doesn't make Windows offer to format it */
    if (Luks->Letter) {
        RtlInitUnicodeString(&Name.Name, MOUNTMGR_DEVICE_NAME);
        if (NT_SUCCESS(IoGetDeviceObjectPointer(&Name.Name, FILE_READ_ATTRIBUTES, &File,
                                                &MountManager))) {
            Ext2LuksVolumeName(&Name, Request->Volume, FALSE);
            Ext2LuksLetter(MountManager, &Name.Name, TRUE);
            ObDereferenceObject(File);
        }
    }

    Ext2LuksForget(Luks);
    if (Handle) {
        Ext2LuksFsControl(Handle, FSCTL_DISMOUNT_VOLUME);
        ZwClose(Handle);
    }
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
    if (Luks && !Ext2LuksIsSame(Luks)) {
        Ext2LuksForget(Luks);
        Ext2LuksDereference(Luks);
        Luks = NULL;
    }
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
        if (!IsLuks)
            Status = STATUS_UNRECOGNIZED_VOLUME;
        else if (!Luks)
            Status = Ext2LuksUnlock(Request, File->DeviceObject, LowerDevice,
                                    Length.Length.QuadPart, Header);
        else
            Request->Content = EXT2_LUKS_CONTENT_EXT;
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
