"""faults.py DIR : changes a copy of the driver so that memory is missing from time to time (faults.h)."""
import os, re, shutil, sys
D = sys.argv[1] + '/Ext4Fsd/'; shutil.copy(os.path.dirname(os.path.abspath(__file__)) + '/faults.h', D + 'include/faults.h')
def edit(f, *subs):
    s = open(D + f, newline='').read()
    for a, b in subs: assert s.count(a) >= 1, (f, a); s = s.replace(a, b, 1)
    open(D + f, 'w', newline='').write(s)
def include(f, first=''):
    s = open(D + f, newline='').read(); i = [m.end() for m in re.finditer(r'#include[^\n]*\n', s)][-1]; open(D + f, 'w', newline='').write(s[:i] + first + '#include "faults.h"\r\n' + s[i:])
edit('block.c', ('        pContext = Ext2AllocatePool(', '        pContext = (IrpContext->MajorFunction == IRP_MJ_WRITE && IsFlagOn(Vcb->Flags, VCB_REMOVABLE_MEDIA) && Ext2Fault(10, 30)) ? NULL : Ext2AllocatePool(')) # only on USB keys
include('ext3/commit.c', '#define FAULTS_COMMIT\r\n'); include('block.c'); include('memory.c'); include('linux.c')
edit('ext3/commit.c', ('    IoReuseIrp(Irp, STATUS_NOT_SUPPORTED);', '    Ext2FaultNote(5); IoReuseIrp(Irp, STATUS_NOT_SUPPORTED);'), ('    Ext2Sleep(50);', '    Ext2FaultNote(6); Ext2Sleep(50);'),
     ('    DbgPrint("Ext2Fsd: journal aborted', '    Ext2FaultNote(7); DbgPrint("Ext2Fsd: journal aborted'), ('    Status = Ext2JournalCommitAll(Vcb);', '    Status = Ext2JournalCommitAll(Vcb); if (IsMemoryMissing(Status)) Ext2FaultNote(8);'))
edit('fsctl.c', ('no memory for the last commit.\\n"));', 'no memory for the last commit.\\n")); InterlockedIncrement(&Ext2Faults[9]);')); include('fsctl.c')
