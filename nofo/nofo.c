/* Test driver: sends a device control without a file object to the file system device of P:, like dev_ioctl of WinBtrfs. */
#include <ntifs.h>
#include <ntdddisk.h>

static VOID Unload(PDRIVER_OBJECT d) { UNREFERENCED_PARAMETER(d); }

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING path)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\GLOBAL??\\P:\\");
    OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK io; HANDLE h; PFILE_OBJECT fo; PDEVICE_OBJECT dev; KEVENT ev; PIRP irp; NTSTATUS s;
    GET_LENGTH_INFORMATION len = { 0 };

    UNREFERENCED_PARAMETER(path); drv->DriverUnload = Unload;
    InitializeObjectAttributes(&oa, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    s = ZwOpenFile(&h, FILE_LIST_DIRECTORY | SYNCHRONIZE, &oa, &io, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(s)) return s;
    s = ObReferenceObjectByHandle(h, 0, *IoFileObjectType, KernelMode, (PVOID *)&fo, NULL);
    if (NT_SUCCESS(s)) {
        dev = IoGetBaseFileSystemDeviceObject(fo);
        KeInitializeEvent(&ev, NotificationEvent, FALSE);
        irp = IoBuildDeviceIoControlRequest(IOCTL_DISK_GET_LENGTH_INFO, dev, NULL, 0, &len, sizeof(len), FALSE, &ev, &io);
        s = STATUS_INSUFFICIENT_RESOURCES;
        if (irp) {
            s = IoCallDriver(dev, irp);
            if (s == STATUS_PENDING) { KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL); s = io.Status; }
            if (NT_SUCCESS(s) && len.Length.QuadPart != 511LL << 20) s = STATUS_DATA_ERROR;
        }
        ObDereferenceObject(fo);
    }
    ZwClose(h);
    return s;
}
