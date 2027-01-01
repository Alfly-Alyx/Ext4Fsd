/* Only for the tests, never in the driver: memory is missing for 3 seconds out of 20, so often in the middle of an operation. Every fifth time
   it is for 15 seconds, and a part of the allocations succeeds. */
#pragma once
__declspec(selectany) volatile LONG Ext2Faults[15];
__declspec(selectany) volatile LONG Ext2FaultSeed;
__declspec(selectany) volatile LONG Ext2Mounting; /* a volume that is not mounted can't be tested */
static __inline BOOLEAN Ext2Fault(int Kind, ULONG Percent)
{
    ULONGLONG   s = KeQueryInterruptTime() / (10 * 1000 * 1000);
    ULONG       r;

    if (Ext2Mounting || s % 20 >= (ULONGLONG)((s / 20) % 5 == 4 ? 15 : 3)) return FALSE;
    if ((s / 20) % 5 != 4) Percent = 100;
    r = (ULONG)InterlockedIncrement(&Ext2FaultSeed) * 2654435761U;
    if ((r >> 8) % 100 >= Percent) return FALSE;
    InterlockedIncrement(&Ext2Faults[Kind]);
    return TRUE;
}
static __inline void Ext2FaultNote(int Kind)
{
    InterlockedIncrement(&Ext2Faults[Kind]);
    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"Ext2Fsd", L"Faults", REG_BINARY, (PVOID)Ext2Faults, sizeof(Ext2Faults));
}
static __inline BOOLEAN Ext2FaultRaise(void) { ExRaiseStatus(STATUS_INSUFFICIENT_RESOURCES); return FALSE; }
#define IoBuildSynchronousFsdRequest(...) (Ext2Fault(0, 100) ? NULL : (IoBuildSynchronousFsdRequest)(__VA_ARGS__))
#define CcPinRead(...) (Ext2Fault(2, 30) ? Ext2FaultRaise() : (CcPinRead)(__VA_ARGS__))
#define ExAllocatePool2(...) (Ext2Fault(11, 30) ? NULL : (ExAllocatePool2)(__VA_ARGS__))
#define ExAllocateFromNPagedLookasideList(l) (Ext2Fault(12, 30) ? NULL : (ExAllocateFromNPagedLookasideList)(l))
#define FsRtlAddLargeMcbEntry(...) (Ext2Fault(3, 30) ? FALSE : (FsRtlAddLargeMcbEntry)(__VA_ARGS__))
#ifdef FAULTS_COMMIT
#define CcCopyRead(...) (Ext2Fault(1, 50) ? Ext2FaultRaise() : (CcCopyRead)(__VA_ARGS__))
#define Ext2AllocatePool(t, s, g) ((g) == 'SJ2E' && Ext2Fault(4, 50) ? NULL : (Ext2AllocatePool)(t, s, g))
#endif
#ifdef FAULTS_BLOCK
#define IoMakeAssociatedIrp(...) (Ext2Fault(13, 30) ? NULL : (IoMakeAssociatedIrp)(__VA_ARGS__))
#define IoAllocateMdl(...) (Ext2Fault(14, 30) ? NULL : (IoAllocateMdl)(__VA_ARGS__))
#endif
