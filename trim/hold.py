"""Test only: a TRIM lasts until another thread has created, written, flushed and deleted a file on the same volume.
This is what BitLocker does with its own files. The result is in the registry, Services\\Ext2Fsd\\Hold."""
F = 'Ext4Fsd/ext3/trim.c'
s = open(F, 'rb').read().decode('latin-1').replace('\r\n', '\n')
CODE = r'''
#include <ntstrsafe.h>
typedef struct { KEVENT Done; LONG Refs; NTSTATUS Status; UNICODE_STRING Name; WCHAR Buffer[200]; ULONG Step; } HOLD, *PHOLD;
static LONG HoldSeen, HoldCount, HoldOk, HoldErrors, HoldTimeouts, HoldWorst, HoldFile, HoldCounts[2], HoldLate[2];
static VOID HoldSet(PCWSTR Name, ULONG Value)
{
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"Ext2Fsd\\Hold", Name, REG_DWORD, &Value, sizeof(Value));
}
static VOID HoldThread(PVOID Context)
{
    PHOLD h = Context; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK io; HANDLE f; LARGE_INTEGER at; ULONG i;
    static UCHAR Data[5000]; FILE_DISPOSITION_INFORMATION d;
    InitializeObjectAttributes(&oa, &h->Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    h->Step = 1;
    h->Status = ZwCreateFile(&f, GENERIC_READ | GENERIC_WRITE | DELETE | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, 0,
                             FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (NT_SUCCESS(h->Status)) {
        for (i = 0; i < 4 && NT_SUCCESS(h->Status); i++) {
            h->Step = 2; at.QuadPart = i * 5000; h->Status = ZwWriteFile(f, NULL, NULL, NULL, &io, Data, sizeof(Data), &at, NULL);
        }
        if (NT_SUCCESS(h->Status)) { h->Step = 3; h->Status = ZwFlushBuffersFile(f, &io); }
        if (NT_SUCCESS(h->Status)) { h->Step = 4; d.DeleteFile = TRUE; h->Status = ZwSetInformationFile(f, &io, &d, sizeof(d), FileDispositionInformation); }
        ZwClose(f);
    }
    KeSetEvent(&h->Done, 0, FALSE);
    if (InterlockedDecrement(&h->Refs) == 0) ExFreePool(h);
    PsTerminateSystemThread(0);
}
static VOID HoldTest(PEXT2_VCB Vcb)
{
    PHOLD h; HANDLE t; ULONG n = InterlockedIncrement(&HoldSeen), len, ms, j = IsVcbJournaling(Vcb) != 0; LARGE_INTEGER to, a, b; NTSTATUS Status;
    union { OBJECT_NAME_INFORMATION o; UCHAR b[512]; } name; WCHAR v[16], txt[200];
    HoldSet(L"Seen", n);
    /* volumes with and without a journal have their own limits */
    if ((j && n > 20 && n % 5) || HoldLate[j] >= 5 || HoldCounts[j] >= 300) return;
    if (!NT_SUCCESS(ObQueryNameString(Vcb->Vpb->RealDevice, &name.o, sizeof(name), &len))) return;
    h = ExAllocatePoolWithTag(NonPagedPool, sizeof(HOLD), 'dloH'); if (!h) return;
    RtlZeroMemory(h, sizeof(*h)); KeInitializeEvent(&h->Done, NotificationEvent, FALSE); h->Refs = 2;
    RtlStringCbPrintfW(h->Buffer, sizeof(h->Buffer), L"%wZ\\hold%d.tmp", &name.o.Name, InterlockedIncrement(&HoldFile));
    RtlInitUnicodeString(&h->Name, h->Buffer);
    if (!NT_SUCCESS(PsCreateSystemThread(&t, THREAD_ALL_ACCESS, NULL, NULL, NULL, HoldThread, h))) { ExFreePool(h); return; }
    ZwClose(t);
    InterlockedIncrement(&HoldCount); HoldSet(j ? L"CountJournal" : L"CountNoJournal", InterlockedIncrement(&HoldCounts[j]));
    KeQuerySystemTime(&a); to.QuadPart = -200000000LL;
    Status = KeWaitForSingleObject(&h->Done, Executive, KernelMode, FALSE, &to);
    KeQuerySystemTime(&b); ms = (ULONG)((b.QuadPart - a.QuadPart) / 10000);
    if ((LONG)ms > HoldWorst) { HoldWorst = ms; HoldSet(L"WorstMs", ms); }
    if (Status == STATUS_TIMEOUT) {
        InterlockedIncrement(&HoldLate[j]); HoldSet(L"Timeouts", n = InterlockedIncrement(&HoldTimeouts));
        RtlStringCbPrintfW(v, sizeof(v), L"Timeout%d", n);
        RtlStringCbPrintfW(txt, sizeof(txt), L"%s step %d journal=%d", h->Buffer, h->Step, IsVcbJournaling(Vcb) != 0);
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"Ext2Fsd\\Hold", v, REG_SZ, txt, (ULONG)(wcslen(txt) + 1) * 2);
    } else if (NT_SUCCESS(h->Status)) HoldSet(L"Ok", InterlockedIncrement(&HoldOk));
    else {
        n = InterlockedIncrement(&HoldErrors); HoldSet(L"Errors", n);
        if (n <= 12) {
            RtlStringCbPrintfW(v, sizeof(v), L"Error%d", n);
            RtlStringCbPrintfW(txt, sizeof(txt), L"%s step %d %08x", h->Buffer, h->Step, h->Status);
            RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"Ext2Fsd\\Hold", v, REG_SZ, txt, (ULONG)(wcslen(txt) + 1) * 2);
        }
    }
    if (InterlockedDecrement(&h->Refs) == 0) ExFreePool(h);
}
'''
i = s.index('#include "ext2fs.h"') if '#include "ext2fs.h"' in s else s.index('#include <ext2fs.h>'); i = s.index('\n', i) + 1
s = s[:i] + CODE + s[i:]
a = '    Status = Ext2DiskIoControl(Vcb->TargetDeviceObject,\n                               IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES,'
assert s.count(a) == 1; s = s.replace(a, '    HoldTest(Vcb);\n' + a)
open(F, 'wb').write(s.replace('\n', '\r\n').encode('latin-1')); print('patched')
