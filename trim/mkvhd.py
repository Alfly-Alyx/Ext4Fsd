"""Prepares the disks that the guest copies to a VHDX file: only what isn't empty. mkvhd.py DIR"""
import os, struct, subprocess, sys
for name, mb, t, o in (('v1', 480, 'ext4', ['-b', '1024']), ('v4', 1000, 'ext4', ['-b', '4096']), ('v3', 1000, 'ext3', ['-b', '4096'])):
    p = '/mnt/w/vhd.img'
    if os.path.exists(p): os.remove(p)
    open(p, 'wb').truncate(mb << 20); subprocess.run(['mkfs.' + t, '-q', '-F', '-E', 'nodiscard,lazy_itable_init=0,lazy_journal_init=0', *o, p], check=True)
    mbr = bytearray(65536); mbr[440:444] = os.urandom(4); mbr[446:462] = struct.pack('<8B2L', 0, 254, 255, 255, 0x83, 254, 255, 255, 2048, mb * 2048); mbr[510:512] = b'\x55\xaa'; n = 0
    with open(p, 'rb') as f, open(sys.argv[1] + '/' + name + '.bin', 'wb') as g:
        g.write(struct.pack('<q', 0) + mbr); off = 1 << 20
        while True:
            b = f.read(65536)
            if not b: break
            if b.count(0) != len(b): g.write(struct.pack('<q', off) + b); n += 1
            off += 65536
    print(name, mb, 'MB,', n, 'pieces of 64 KB'); os.remove(p)
