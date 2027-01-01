"""aims.py DIR NAME : changes a copy of the driver so that one chosen thing fails once (aims.h). With the name "aimold", the corrections that these tests
are about are taken away first (unfixed.patch): the tests must see the difference."""
import os, re, shutil, subprocess, sys
H = os.path.dirname(os.path.abspath(__file__)); D = sys.argv[1] + '/Ext4Fsd/'; shutil.copy(H + '/aims.h', D + 'include/aims.h')
if sys.argv[2] == 'aimold': subprocess.run(['git', 'apply', '--whitespace=nowarn', H + '/unfixed.patch'], cwd=sys.argv[1], check=True)
def edit(f, *subs):
    s = open(D + f, newline='', encoding='latin1').read(); i = [m.end() for m in re.finditer(r'#include[^\n]*\n', s)][-1]; s = s[:i] + '#include "aims.h"\r\n' + s[i:]
    for a, b in subs: a = a.replace('\n', '\r\n'); assert s.count(a) == 1, (f, a, s.count(a)); s = s.replace(a, b.replace('\n', '\r\n'))
    open(D + f, 'w', newline='', encoding='latin1').write(s)
# 1: no block of a directory can be read while a name is looked for, or before the directory is deleted
edit('ext3/htree.c', ('int ext3_is_dir_empty(struct', '#define ext3_bread(icb, dir, b, err) (Ext2AimOften(1) ? (*(err) = -ENOMEM, (struct buffer_head *)NULL) : (ext3_bread)(icb, dir, b, err))\nint ext3_is_dir_empty(struct'),
     ('        bh = ext3_dx_find_entry(icb, dentry, res_dir, &err);\n', '        if (Ext2AimOften(1)) { bh = NULL; err = -ENOMEM; } else\n        bh = ext3_dx_find_entry(icb, dentry, res_dir, &err);\n'),
     ('\n    *res_dir = NULL;\n', '\n    if (namelen == 4 && !memcmp(dentry->d_name.name, "aim", 3)) Ext2AimNow = dentry->d_name.name[3] - \'0\';\n    *res_dir = NULL;\n'))
# 2: the cache manager has no memory for a write
edit('write.c', ('                CcCopyWrite(FileObject, &ByteOffset, Length, TRUE, Buffer);', '                if (Ext2Aim(2)) Ext2AimRaise(STATUS_FILE_LOCK_CONFLICT);\n                CcCopyWrite(FileObject, &ByteOffset, Length, TRUE, Buffer);'))
# 3: no memory to write the metadata to its final place. 4: none to begin a transaction that is larger than the journal. 6: such a transaction, without a failure
edit('ext3/commit.c', ('    Status = Ext2JournalWritePending(Vcb, !Journal->PendingSuper);', '    Status = Ext2Aim(3) ? STATUS_INSUFFICIENT_RESOURCES : Ext2JournalWritePending(Vcb, !Journal->PendingSuper);'),
     ('    if (Journal->PendingBlocks + Needed + 1 > Size) {', '    if (Journal->PendingBlocks + Needed + 1 > Size || ((Ext2AimIs(4) || Ext2Aim(6)) && (Journal->PendingBlocks ? Ext2AimHit(0) : TRUE))) {'),
     ('Ext2JournalWriteSuper(Vcb, FALSE, TRUE, FALSE);', '(Ext2Aim(4) ? STATUS_INSUFFICIENT_RESOURCES : Ext2JournalWriteSuper(Vcb, FALSE, TRUE, FALSE));'))
#    (the counter 0 tells how often the log still had other transactions then)
# 5 and 7: the volume must be verified when the memory manager makes a file longer for a section. The lazy writer also sets a size (AdvanceOnly)
s = '''        /* check Vcb */
        Vcb = (PEXT2_VCB) DeviceObject->DeviceExtension;
        ASSERT(Vcb != NULL);
        ASSERT((Vcb->Identifier.Type == EXT2VCB) &&
               (Vcb->Identifier.Size == sizeof(EXT2_VCB)));
        if (!IsMounted(Vcb)) {
            Status = STATUS_INVALID_DEVICE_REQUEST;
'''
edit('fileinfo.c', (s, '        if (IsFlagOn(Irp->Flags, IRP_PAGING_IO) && !IoStackLocation->Parameters.SetFile.AdvanceOnly && Ext2Aim(5)) { Ext2NormalizeAndRaiseStatus(IrpContext, STATUS_CANT_WAIT); }\n        if (IsFlagOn(Irp->Flags, IRP_PAGING_IO) && !IoStackLocation->Parameters.SetFile.AdvanceOnly && Ext2Aim(7)) { Ext2NormalizeAndRaiseStatus(IrpContext, STATUS_VERIFY_REQUIRED); }\n' + s))
