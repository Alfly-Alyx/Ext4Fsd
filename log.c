/* Only for the test: write each open, close and control of a volume to the debug port of QEMU, with the program that asked for it. */
NTKERNELAPI PCHAR PsGetProcessImageFileName (IN PEPROCESS Process);

VOID
Ext2CompleteLogged (IN PIRP Irp, IN CCHAR Boost)
{
    PIO_STACK_LOCATION  Sp = NULL;
    PEXT2_VCB           Vcb;
    PETHREAD            Thread = Irp->Tail.Overlay.Thread;
    LARGE_INTEGER       Now, Local;
    TIME_FIELDS         T;
    CHAR                Line[400];
    LONG                n;

    if (Irp->CurrentLocation <= Irp->StackCount) {
        Sp = IoGetCurrentIrpStackLocation(Irp);
    }
    if (KeGetCurrentIrql() == PASSIVE_LEVEL && Sp && Sp->DeviceObject && Sp->DeviceObject->DeviceExtension &&
        (Sp->MajorFunction == IRP_MJ_CREATE || Sp->MajorFunction == IRP_MJ_CLEANUP || Sp->MajorFunction == IRP_MJ_CLOSE ||
         Sp->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL)) {
        /* the last close frees the Vcb */
        Vcb = Sp->MajorFunction == IRP_MJ_CLOSE ? NULL : (PEXT2_VCB)Sp->DeviceObject->DeviceExtension;
        if (Vcb && Vcb->Identifier.Type != EXT2VCB) Vcb = NULL;
        KeQuerySystemTime(&Now); ExSystemTimeToLocalTime(&Now, &Local); RtlTimeToTimeFields(&Local, &T);
        n = _snprintf(Line, sizeof(Line) - 1, "%02d:%02d:%02d.%03d %-15s %s %08x = %08x file %p vcb %p handles %d volume %d flags %08x %.60wZ\n",
                      T.Hour, T.Minute, T.Second, T.Milliseconds, Thread ? PsGetProcessImageFileName(IoThreadToProcess(Thread)) : "?",
                      Sp->MajorFunction == IRP_MJ_CREATE ? "open " : Sp->MajorFunction == IRP_MJ_CLEANUP ? "clean" : Sp->MajorFunction == IRP_MJ_CLOSE ? "close" : "fsctl",
                      Sp->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL ? Sp->Parameters.FileSystemControl.FsControlCode : Sp->MinorFunction,
                      Irp->IoStatus.Status, Sp->FileObject, Vcb, Vcb ? (int)Vcb->OpenHandleCount : -1, Vcb ? (int)Vcb->OpenVolumeCount : -1, Vcb ? (unsigned)Vcb->Flags : 0,
                      Sp->FileObject && Sp->MajorFunction == IRP_MJ_CREATE ? &Sp->FileObject->FileName : NULL);
        Line[sizeof(Line) - 1] = 0;
        if (n < 0) { Line[sizeof(Line) - 2] = '\n'; n = sizeof(Line) - 1; }
        WRITE_PORT_BUFFER_UCHAR((PUCHAR)(ULONG_PTR)0xe9, (PUCHAR)Line, n);
    }
    IoCompleteRequest(Irp, Boost);
}
