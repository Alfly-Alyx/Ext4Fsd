#!/usr/bin/env python3
"""mk.py OUT SEED mkfs-options... : a volume with fragmented files (each freed block will have to be used again) and with extended attributes."""
import os, subprocess, sys
def data(seed, n): return bytes((i * 31 + seed * 7 + (i >> 8) * 13 + (i >> 16)) & 255 for i in range(n))
def run(*c): subprocess.run(c, check=True, stdout=subprocess.DEVNULL)
o = sys.argv[1]; m = o + '.mnt'; os.makedirs(m, exist_ok=True); open(o, 'wb').truncate(48 << 20)
if 'SPLIT' in os.environ:
    # Blocks of 1 KiB, files that Linux reserved without writing them (s5 in 850 pieces), and almost no free block
    import ctypes; libc = ctypes.CDLL(None, use_errno=True); K = 1024
    run('mkfs.ext4', '-q', '-F', '-b', '1024', '-m', '0', *sys.argv[2:], o); run('mount', '-o', 'loop', o, m)
    try:
        d = os.path.basename(subprocess.run(['findmnt', '-no', 'SOURCE', m], capture_output=True, text=True).stdout.strip()); open('/sys/fs/ext4/%s/reserved_clusters' % d, 'w').write('0')
        def reserve(n, z):
            with open(m + '/' + n, 'wb') as f: os.posix_fallocate(f.fileno(), 0, z)
        def fill(n):
            with open(m + '/' + n, 'wb', 0) as f:
                try:
                    while True: f.write(b'y' * K); f.tell() % (512 * K) or os.fsync(f.fileno())
                except OSError: pass
                try: os.fsync(f.fileno())
                except OSError: pass
        for i in range(1, 6):
            with open(m + '/hole%d' % i, 'wb') as f: f.truncate(1 << 20)
        for i in range(1, 5): reserve('s%d' % i, 6 << 20)
        reserve('comb', 10 << 20); fill('fill'); c = os.open(m + '/comb', os.O_RDWR)
        os.truncate(m + '/fill', os.path.getsize(m + '/fill') - 200 * K); os.sync() # for the extents of comb
        for k in range(0, 10 << 10, 12): assert libc.fallocate(c, 3, ctypes.c_long(k * K), ctypes.c_long(6 * K)) == 0, ctypes.get_errno()
        os.close(c); os.sync(); reserve('s5', 5 << 20); fill('fill2'); os.truncate(m + '/fill2', os.path.getsize(m + '/fill2') // K * K - 30 * K); os.sync(); print('free blocks', os.statvfs(m).f_bfree)
    finally: run('umount', m)
    print(subprocess.run(['e2fsck', '-fn', o], capture_output=True, text=True).stdout[-300:])
    for p in ('s1', 's5'): print(p, subprocess.run(['debugfs', '-R', 'ex /' + p, o], capture_output=True, text=True).stdout[:500])
    sys.exit()
run('mkfs.ext4', '-q', '-F', '-b', '4096', '-m', '0', '-N', '13000', *sys.argv[2:], o); run('mount', '-o', 'loop,user_xattr', o, m)
try:
    d = os.path.basename(subprocess.run(['findmnt', '-no', 'SOURCE', m], capture_output=True, text=True).stdout.strip()); open('/sys/fs/ext4/%s/reserved_clusters' % d, 'w').write('0') # Linux keeps some blocks for itself
    os.mkdir(m + '/x'); big = bytes(range(33, 123)) * 33
    for i in range(1, 9):
        open('%s/x/s%d' % (m, i), 'wb').write(data(i, 500)); os.setxattr('%s/x/s%d' % (m, i), 'user.big', big) # the same: one shared block
        open('%s/x/u%d' % (m, i), 'wb').write(data(20 + i, 500)); os.setxattr('%s/x/u%d' % (m, i), 'user.big', big[:-4] + b'%04d' % i)
    with open(m + '/x/hole', 'wb') as f: f.write(b'start'); f.truncate(1000 * 4096)
    os.mkdir(m + '/p'); os.mkdir(m + '/g'); os.sync(); n = 0
    try:
        while True:
            with open('%s/p/%d' % (m, n), 'wb') as f: f.write(b'x' * 4096)
            n += 1
            if n % 500 == 0: os.sync()
    except OSError as e: print('small files', n, e)
    os.sync()
    for i in range(n + 1):
        if i // int(os.environ.get('PIECE', 1)) % 2 == 0 and os.path.exists('%s/p/%d' % (m, i)): os.remove('%s/p/%d' % (m, i))
    os.sync()
    for i in range(1, 10):
        with open('%s/g/g%d' % (m, i), 'wb') as f: f.write(data(100 + i, 4096 * (1500 if i == 9 else 400))); f.flush(); os.fsync(f.fileno())
    s = os.statvfs(m); print('free blocks', s.f_bfree); k = 0
    if s.f_bfree > 40:
        with open(m + '/fill', 'wb') as f: f.write(b'y' * 4096 * (s.f_bfree - 45)); f.flush(); os.fsync(f.fileno())
    s = os.statvfs(m); print('free blocks', s.f_bfree)
finally: run('umount', m)
print(subprocess.run(['e2fsck', '-fn', o], capture_output=True, text=True).stdout[-300:])
for p in ('g/g1', 'g/g9'): print(p, subprocess.run(['debugfs', '-R', 'ex /' + p, o], capture_output=True, text=True).stdout[:600])
print(subprocess.run(['debugfs', '-R', 'stat /x/s3', o], capture_output=True, text=True).stdout[:900])
