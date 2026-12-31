/* Test driver: filter above one volume, that remembers the device controls the volume gets, with their input,
   their output and their result. \\.\vlog gives them when it is read, and forgets them. */
#include <ntifs.h>
#include <ntdddisk.h>

typedef struct { ULONG Code, Status, InLength, OutLength; UCHAR In[32], Out[32]; CHAR Process[16]; } ENTRY;   /* 96 bytes */
typedef struct { PDEVICE_OBJECT Lower; } EXT;
#define COUNT 8000
static ENTRY Log[COUNT]; static LONG Used; static PDEVICE_OBJECT Ctl;
NTKERNELAPI PCHAR PsGetProcessImageFileName(PEPROCESS Process);
DRIVER_INITIALIZE DriverEntry;

static NTSTATUS Done(PDEVICE_OBJECT d, PIRP irp, PVOID c)
{
    ENTRY *e = c; ULONG n = (ULONG)irp->IoStatus.Information;
    UNREFERENCED_PARAMETER(d);
    e->Status = (ULONG)irp->IoStatus.Status;
    if (NT_SUCCESS(irp->IoStatus.Status) && (e->Code & 3) == METHOD_BUFFERED && irp->AssociatedIrp.SystemBuffer) {
        e->OutLength = n; if (n > sizeof(e->Out)) n = sizeof(e->Out); if (n > irp->IoStatus.Information) n = 0;
        RtlCopyMemory(e->Out, irp->AssociatedIrp.SystemBuffer, n);
    }
    if (irp->PendingReturned) IoMarkIrpPending(irp);
    return STATUS_CONTINUE_COMPLETION;
}

static NTSTATUS Finish(PIRP irp, NTSTATUS s, ULONG_PTR n) { irp->IoStatus.Status = s; irp->IoStatus.Information = n; IoCompleteRequest(irp, IO_NO_INCREMENT); return s; }

static NTSTATUS Any(PDEVICE_OBJECT d, PIRP irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp); EXT *x = d->DeviceExtension; PDEVICE_OBJECT lower;
    if (d == Ctl) {
        if (sp->MajorFunction == IRP_MJ_READ) {
            ULONG n = (ULONG)Used; if (n > COUNT) n = COUNT; n *= sizeof(ENTRY); if (n > sp->Parameters.Read.Length) n = sp->Parameters.Read.Length;
            RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, Log, n); RtlZeroMemory(Log, sizeof(Log)); InterlockedExchange(&Used, 0); return Finish(irp, STATUS_SUCCESS, n);
        }
        return Finish(irp, STATUS_SUCCESS, 0);
    }
    lower = x->Lower;
    if (sp->MajorFunction == IRP_MJ_DEVICE_CONTROL || sp->MajorFunction == IRP_MJ_INTERNAL_DEVICE_CONTROL) {
        LONG i = InterlockedIncrement(&Used) - 1;
        if (i < COUNT) {
            ENTRY *e = &Log[i]; ULONG n = sp->Parameters.DeviceIoControl.InputBufferLength;
            e->Code = sp->Parameters.DeviceIoControl.IoControlCode; e->InLength = n; e->Status = STATUS_PENDING; if (n > sizeof(e->In)) n = sizeof(e->In);
            if ((e->Code & 3) == METHOD_BUFFERED && irp->AssociatedIrp.SystemBuffer) RtlCopyMemory(e->In, irp->AssociatedIrp.SystemBuffer, n);
            RtlCopyMemory(e->Process, PsGetProcessImageFileName(PsGetCurrentProcess()), 15);
            IoCopyCurrentIrpStackLocationToNext(irp); IoSetCompletionRoutine(irp, Done, e, TRUE, TRUE, TRUE); return IoCallDriver(lower, irp);
        }
    }
    if (sp->MajorFunction == IRP_MJ_PNP && sp->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        NTSTATUS s; irp->IoStatus.Status = STATUS_SUCCESS; IoSkipCurrentIrpStackLocation(irp); s = IoCallDriver(lower, irp); IoDetachDevice(lower); IoDeleteDevice(d); return s;
    }
    IoSkipCurrentIrpStackLocation(irp); return IoCallDriver(lower, irp);
}

static NTSTATUS Add(PDRIVER_OBJECT drv, PDEVICE_OBJECT pdo)
{
    PDEVICE_OBJECT d; EXT *x; NTSTATUS s = IoCreateDevice(drv, sizeof(EXT), NULL, FILE_DEVICE_DISK, 0, FALSE, &d);
    if (!NT_SUCCESS(s)) return s;
    x = d->DeviceExtension; x->Lower = IoAttachDeviceToDeviceStack(d, pdo); if (!x->Lower) { IoDeleteDevice(d); return STATUS_NO_SUCH_DEVICE; }
    d->DeviceType = x->Lower->DeviceType; d->Characteristics = x->Lower->Characteristics; d->Flags |= x->Lower->Flags & (DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE | DO_POWER_INRUSH);
    d->Flags &= ~DO_DEVICE_INITIALIZING; return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING path)
{
    UNICODE_STRING n = RTL_CONSTANT_STRING(L"\\Device\\vlog"), l = RTL_CONSTANT_STRING(L"\\DosDevices\\vlog"); int i; NTSTATUS s;
    UNREFERENCED_PARAMETER(path);
    s = IoCreateDevice(drv, 0, &n, FILE_DEVICE_UNKNOWN, 0, FALSE, &Ctl); if (!NT_SUCCESS(s)) return s;
    Ctl->Flags |= DO_BUFFERED_IO; IoCreateSymbolicLink(&l, &n);
    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) drv->MajorFunction[i] = Any;
    drv->DriverExtension->AddDevice = Add; Ctl->Flags &= ~DO_DEVICE_INITIALIZING; return STATUS_SUCCESS;
}
