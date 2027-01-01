"""trace.py DIR : adds trace.c to a copy of the driver, only for the test"""
import sys, os
d = sys.argv[1] + '/Ext4Fsd/'; here = os.path.dirname(os.path.abspath(__file__))
def ed(f, a, b):
    s = open(d + f, 'rb').read().decode('latin1').replace('\r\n', '\n'); assert s.count(a) == 1, (f, a, s.count(a)); open(d + f, 'wb').write(s.replace(a, b).replace('\n', '\r\n').encode('latin1'))
ed('dispatch.c', '\nNTSTATUS\nExt2BuildRequest (PDEVICE_OBJECT   DeviceObject, PIRP Irp)\n{', '\n#include <stdio.h>\n' + open(here + '/trace.c').read() + '\nNTSTATUS\nExt2BuildRequest2 (PDEVICE_OBJECT   DeviceObject, PIRP Irp)\n{')
ed('fastio.c', '''            if (IoStatus)
                Length = (ULONG)IoStatus->Information;
        }
''', '''            if (IoStatus)
                Length = (ULONG)IoStatus->Information;
        }
        { VOID TrFast(PFILE_OBJECT f, LONGLONG o, ULONG l, PVOID d, ULONG r); TrFast(FileObject, FileOffset->QuadPart, Length, Buffer, Status); }
''')
