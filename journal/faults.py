"""faults.py DIR NAME : changes a copy of the driver so that memory is missing from time to time (faults.h). With the name "shortage", it also waits for memory
0.3 s instead of 10 s: operations stop in the middle, and the journal must keep the volume undamaged."""
import os, re, shutil, sys
D = sys.argv[1] + '/Ext4Fsd/'; shutil.copy(os.path.dirname(os.path.abspath(__file__)) + '/faults.h', D + 'include/faults.h')
def edit(f, *subs):
    s = open(D + f, newline='').read()
    for a, b in subs: assert s.count(a) >= 1, (f, a); s = s.replace(a, b, 1)
    open(D + f, 'w', newline='').write(s)
def include(f, first=''):
    s = open(D + f, newline='').read(); i = [m.end() for m in re.finditer(r'#include[^\n]*\n', s)][-1]; open(D + f, 'w', newline='').write(s[:i] + first + '#include "faults.h"\r\n' + s[i:])
edit('block.c', ('        pContext = Ext2AllocatePool(', '        pContext = (IrpContext->MajorFunction == IRP_MJ_WRITE && IsFlagOn(Vcb->Flags, VCB_REMOVABLE_MEDIA) && Ext2Fault(10, 30)) ? NULL : Ext2AllocatePool(')) # only on USB keys
include('ext3/commit.c', '#define FAULTS_COMMIT\r\n' + ('#define FAULTS_SINGLE\r\n' if sys.argv[2] == 'memory' else '')); include('block.c', '#define FAULTS_BLOCK\r\n'); include('memory.c'); include('linux.c'); include('misc.c'); include('debug.c'); include('ext3/generic.c'); include('ext3/indirect.c')
s = open(D + 'fsctl.c', newline='').read(); a = '\r\nNTSTATUS\r\nExt2MountVolume (IN PEXT2_IRP_CONTEXT IrpContext)\r\n'; assert s.count(a) == 1; i = s.index('\r\n}\r\n', s.index(a)) + 5
s = s[:i] + a + '{\r\n    NTSTATUS Status;\r\n    InterlockedIncrement(&Ext2Mounting); Status = Ext2MountVolumeOnce(IrpContext); InterlockedDecrement(&Ext2Mounting);\r\n    return Status;\r\n}\r\n' + s[i:]
open(D + 'fsctl.c', 'w', newline='').write(s.replace(a, a.replace('Ext2MountVolume', 'Ext2MountVolumeOnce'), 1))
if sys.argv[2] == 'shortage': edit('misc.c', ('((ULONGLONG)10 * 10 * 1000 * 1000)', '((ULONGLONG)3 * 1000 * 1000)')); edit('ext3/indirect.c', ('Tries < 200', 'Tries < 6')); edit('ext3/generic.c', ('Tries >= 200', 'Tries >= 6'))
edit('ext3/commit.c', ('    IoReuseIrp(Irp, STATUS_NOT_SUPPORTED);', '    Ext2FaultNote(5); IoReuseIrp(Irp, STATUS_NOT_SUPPORTED);'), ('    Ext2Sleep(50);', '    Ext2FaultNote(6); Ext2Sleep(50);'),
     ('    DbgPrint("Ext2Fsd: journal aborted', '    Ext2FaultNote(7); DbgPrint("Ext2Fsd: journal aborted'), ('    Status = Ext2JournalCommitAll(Vcb, bLogOnly);', '    Ext2FaultCommit(); Status = Ext2JournalCommitAll(Vcb, bLogOnly); if (IsMemoryMissing(Status)) Ext2FaultNote(8);'))
edit('fsctl.c', ('no memory for the last commit.\\n"));', 'no memory for the last commit.\\n")); InterlockedIncrement(&Ext2Faults[9]);')); include('fsctl.c')
