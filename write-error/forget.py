#!/usr/bin/env python3
"""forget.py SOURCES : a driver for the tests only. Once the disk has refused a page of a file, it tells Windows
that the page was written: Windows forgets it at once, which it does only rarely by itself."""
import sys
def edit(f, a, b, last=False):
    p = '%s/Ext4Fsd/%s' % (sys.argv[1], f); t = open(p, 'rb').read().decode('latin1').replace('\r\n', '\n'); n = t.count(a)
    if n != 1: sys.exit('forget.py: %d times in %s: %s' % (n, f, a))
    open(p, 'wb').write(t.replace(a, b).replace('\n', '\r\n').encode('latin1'))
a = '''        Xcb->Refused.Time = KeQueryInterruptTime();
    }
    KeReleaseSpinLock(&Xcb->Refused.Lock, Irql);
'''
edit('flush.c', a, a + '''    if (!NT_SUCCESS(Status) && Xcb->Identifier.Type == EXT2FCB) {
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = IrpSp->Parameters.Write.Length;
    }
''')
edit('read.c', '        Ext2NoteWrite(Irp, Status);\n', '        Ext2NoteWrite(Irp, Status);\n        Status = Irp->IoStatus.Status;\n')
