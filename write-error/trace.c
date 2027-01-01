
/* Only for the test: what the server asks for the files whose name has "tr" and a digit, read with the file "xtrace" */
#pragma warning(disable: 4057 4100 4101 4102 4127 4189 4201 4244 4267 4302 4311 4312 4706 4995 4996)
static PCHAR TrBuf; static LONG TrPos; static LONG TrNo;
#define TRMAX (4 * 1024 * 1024)
static VOID TrLine(PCHAR s) { ULONG n = (ULONG)strlen(s); LONG p; if (!TrBuf) { PVOID b = Ext2AllocatePool(NonPagedPool, TRMAX + 4096, 'rTxE'); if (!b) return; RtlZeroMemory(b, TRMAX + 4096); if (InterlockedCompareExchangePointer((PVOID *)&TrBuf, b, NULL)) Ext2FreePool(b, 'rTxE'); }
    p = InterlockedExchangeAdd(&TrPos, (LONG)n); if (p + n < TRMAX) RtlCopyMemory(TrBuf + p, s, n); }
static BOOLEAN TrName(PUNICODE_STRING u, PCWSTR w) { ULONG i, n = u->Length / 2, k = (ULONG)wcslen(w); if (!u->Buffer || n < k) return FALSE; for (i = 0; i + k <= n; i++) if (!_wcsnicmp(u->Buffer + i, w, k)) return TRUE; return FALSE; }
static LONG TrBefore(PIRP Irp) {
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp); PFILE_OBJECT f = s->FileObject; PEXT2_FCB c; CHAR b[300]; LONG no; ULONG q[2] = { 0xdead, 0xdead }; PUCHAR d; ULONG l = 0, k; LONGLONG o = 0; LONG z = -1;
    if (!f) return 0;
    if (s->MajorFunction == IRP_MJ_CREATE && KeGetCurrentIrql() == PASSIVE_LEVEL && TrName(&f->FileName, L"xtrace")) { LONG p, t = min(TrPos, TRMAX); WCHAR v[16];
        for (p = 0, k = 0; p < t; p += 60000, k++) { v[0] = L'x'; v[1] = (WCHAR)(L'0' + k / 10); v[2] = (WCHAR)(L'0' + k % 10); v[3] = 0; RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, L"\\Registry\\Machine\\SOFTWARE\\ExtTr", v, REG_BINARY, TrBuf + p, min(60000, t - p)); } TrPos = 0; return 0; }
    if (!TrName(&f->FileName, L"tr1") && !TrName(&f->FileName, L"tr2")) return 0;
    no = InterlockedIncrement(&TrNo); c = s->MajorFunction == IRP_MJ_CREATE ? NULL : f->FsContext;
    switch (s->MajorFunction) { case IRP_MJ_READ: case IRP_MJ_WRITE: l = s->Parameters.Write.Length; o = s->Parameters.Write.ByteOffset.QuadPart; break; case IRP_MJ_SET_INFORMATION: l = s->Parameters.SetFile.FileInformationClass; __try { o = *(LONGLONG *)Irp->AssociatedIrp.SystemBuffer; } __except (1) { } break; case IRP_MJ_QUERY_INFORMATION: l = s->Parameters.QueryFile.FileInformationClass; break; case IRP_MJ_FILE_SYSTEM_CONTROL: l = s->Parameters.FileSystemControl.FsControlCode; break; case IRP_MJ_CREATE: l = s->Parameters.Create.Options; o = Irp->Overlay.AllocationSize.QuadPart; break; }
    if (s->MajorFunction == IRP_MJ_WRITE && !(s->MinorFunction & IRP_MN_MDL)) { __try { d = Irp->MdlAddress ? MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority) : Irp->UserBuffer; if (d) { q[0] = *(PULONG)d; q[1] = *(PULONG)(d + l - 4); if (!(Irp->Flags & IRP_PAGING_IO)) for (z = 0, k = 0; k + 4096 <= l; k += 4096) if (!*(PULONG)(d + k) && !*(PULONG)(d + k + 8)) z++; } } __except (1) { } }
    _snprintf(b, sizeof(b) - 1, "%d mj %x.%x fo %x ff %x irp %x len %x off %I64x data %08x..%08x zeropages %d size %I64x valid %I64x alloc %I64x fcb %x thread %x\n", no, s->MajorFunction, s->MinorFunction, (ULONG)(ULONG_PTR)f & 0xffffff, f->Flags, Irp->Flags, l, o, q[0], q[1], z, c ? c->Header.FileSize.QuadPart : -1, c ? c->Header.ValidDataLength.QuadPart : -1, c ? c->Header.AllocationSize.QuadPart : -1, c ? c->Flags : 0, (ULONG)(ULONG_PTR)PsGetCurrentThread() & 0xffffff); b[sizeof(b) - 1] = 0; TrLine(b); return no; }
static VOID TrAfter(LONG no, NTSTATUS Status) { CHAR b[40]; if (no) { _snprintf(b, sizeof(b) - 1, "  %d -> %x\n", no, Status); b[sizeof(b) - 1] = 0; TrLine(b); } }
VOID TrFast(PFILE_OBJECT f, LONGLONG o, ULONG l, PVOID d, ULONG r) { CHAR b[200]; PEXT2_FCB c = f->FsContext; ULONG q = 0xdead; if (!TrName(&f->FileName, L"tr1") && !TrName(&f->FileName, L"tr2")) return; __try { q = *(PULONG)d; } __except (1) { }
    _snprintf(b, sizeof(b) - 1, "fast write fo %x len %x off %I64x data %08x size %I64x valid %I64x -> %d\n", (ULONG)(ULONG_PTR)f & 0xffffff, l, o, q, c->Header.FileSize.QuadPart, c->Header.ValidDataLength.QuadPart, r); b[sizeof(b) - 1] = 0; TrLine(b); }
NTSTATUS
Ext2BuildRequest2 (PDEVICE_OBJECT DeviceObject, PIRP Irp);
NTSTATUS
Ext2BuildRequest (PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    LONG n = (Ext2IsLuksDevice(DeviceObject) || IsExt2FsDevice(DeviceObject)) ? 0 : TrBefore(Irp); NTSTATUS Status = Ext2BuildRequest2(DeviceObject, Irp); TrAfter(n, Status); return Status;
}
