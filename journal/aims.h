/* Only for the tests, never in the driver: one failure at a chosen moment. The program chooses it by looking for the name "aim1" to "aim7" in a
   directory, "aim0" ends it. Each one comes once, except for the first. */
#pragma once
__declspec(selectany) volatile LONG Ext2AimNow;
__declspec(selectany) volatile LONG Ext2AimHits[8];
static __inline BOOLEAN Ext2AimHit(int Kind)
{
    InterlockedIncrement(&Ext2AimHits[Kind]);
    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"Ext2Fsd", L"Aims", REG_BINARY, (PVOID)Ext2AimHits, sizeof(Ext2AimHits));
    return TRUE;
}
static __inline BOOLEAN Ext2AimIs(int Kind) { return Ext2AimNow == Kind; }
static __inline BOOLEAN Ext2AimOften(int Kind) { return Ext2AimNow == Kind && Ext2AimHit(Kind); }
static __inline BOOLEAN Ext2Aim(int Kind) { return InterlockedCompareExchange(&Ext2AimNow, 0, Kind) == Kind && Ext2AimHit(Kind); }
static __inline BOOLEAN Ext2AimRaise(NTSTATUS Status) { ExRaiseStatus(Status); return FALSE; }
