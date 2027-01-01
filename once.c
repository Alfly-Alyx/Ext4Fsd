
/* Only for the test: stop Windows when a request is completed a second time, with both stacks in the memory of this thread. */
static struct { PVOID Irp; NTSTATUS Status; PVOID Thread; PVOID Stack[10]; } OnceRing[1024];
static LONG OnceNext = 0;

VOID
Ext2CompleteOnce (IN PIRP Irp, IN CCHAR Boost)
{
    PDEVICE_OBJECT  Device = NULL;
    ULONG           i, j, Last = (ULONG)OnceNext;
    volatile PVOID  First[16];

    if (Irp->CurrentLocation <= Irp->StackCount) {
        Device = IoGetCurrentIrpStackLocation(Irp)->DeviceObject;
    }
    /* after the first time, the location is the one of the driver above */
    if (Device == NULL || Device->DriverObject != Ext2Global->DiskdevObject->DriverObject) {
        for (i = 0; i < 16; i++) First[i] = (PVOID)(ULONG_PTR)0x1111111111111111;
        for (i = 1; i <= 1024; i++) {
            j = (Last - i) & 1023;
            if (OnceRing[j].Irp == Irp) {
                First[1] = (PVOID)(ULONG_PTR)(ULONG)OnceRing[j].Status; First[2] = OnceRing[j].Thread;
                for (i = 0; i < 10; i++) First[3 + i] = OnceRing[j].Stack[i];
                break;
            }
        }
        KeBugCheckEx(0xE2, (ULONG_PTR)Irp, (ULONG_PTR)(ULONG)Irp->IoStatus.Status, (ULONG_PTR)First[1], (ULONG_PTR)&First[0]);
    }
    j = (ULONG)(InterlockedIncrement(&OnceNext) - 1) & 1023;
    RtlZeroMemory(OnceRing[j].Stack, sizeof(OnceRing[j].Stack));
    OnceRing[j].Status = Irp->IoStatus.Status; OnceRing[j].Thread = PsGetCurrentThread();
    RtlCaptureStackBackTrace(1, 10, OnceRing[j].Stack, NULL);
    OnceRing[j].Irp = Irp;
    IoCompleteRequest(Irp, Boost);
}
