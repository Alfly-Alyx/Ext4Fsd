# disk.py make DIR : ext4 volumes with empty encrypted directories (fscrypt).  disk.py check DIR NAME : e2fsck, then
# compares what Linux reads with the key and what Windows says it wrote (expected.txt on the volume)
import fcntl, hashlib, os, struct, subprocess, sys
run = lambda *a: subprocess.run(a, check=True); D = sys.argv[2]; os.makedirs(D, exist_ok=True); os.makedirs('m', exist_ok=True)
KEYS = [bytes(range(64)), bytes(range(100, 164))]
def addkey(fd, v, key):
    if v == 2: a = bytearray(struct.pack('<II32sII8I', 2, 0, b'\0' * 32, len(key), 0, *[0] * 8) + key)
    else: kid = hashlib.sha512(hashlib.sha512(key).digest()).digest()[:8]; a = bytearray(struct.pack('<II8s24sII8I', 1, 0, kid, b'\0' * 24, len(key), 0, *[0] * 8) + key)
    fcntl.ioctl(fd, (3 << 30) | (80 << 16) | (ord('f') << 8) | 23, a, True); return bytes(a[8:24]) if v == 2 else kid
def policy(d, v, kid, pad):
    os.makedirs(d); f = os.open(d, os.O_RDONLY); fcntl.ioctl(f, (2 << 30) | (12 << 16) | (ord('f') << 8) | 19, struct.pack('<BBBB4s16s', 2, 1, 4, pad, b'\0' * 4, kid) if v == 2 else struct.pack('<BBBB8s', 0, 1, 4, pad, kid)); os.close(f)
sha = lambda b: hashlib.sha256(b).hexdigest()
VERSION = {'V2': 2, 'V1': 1, 'SMALL': 2, 'BLOCKS': 2}
def make(name, bs, pad, mb, opts):
    v = VERSION[name]; r = '%s/%s.raw' % (D, name); run('truncate', '-s', '%dM' % (mb + 2), r); subprocess.run(['sfdisk', '-q', r], input=b'2048,%d,7' % (mb * 2048), check=True)
    run('truncate', '-s', '%dM' % mb, 'fs.img'); run('mkfs.ext4', '-q', '-F', '-b', str(bs), '-L', name, '-O', 'encrypt,^metadata_csum_seed,^orphan_file' + opts, 'fs.img'); run('mount', '-o', 'loop', 'fs.img', 'm')
    fd = os.open('m', os.O_RDONLY); policy('m/private', v, addkey(fd, v, KEYS[0]), pad); policy('m/second', v, addkey(fd, v, KEYS[1]), pad); os.mkdir('m/normal')
    os.mkdir('m/private/linux'); open('m/private/linux/old.bin', 'wb').write(bytes(range(256)) * 1000); open('m/private/linux/change me.bin', 'wb').write(b'L' * 70000); os.setxattr('m/private/linux/old.bin', 'user.color', b'blue')
    for i in range(300): open('m/private/linux/linux file %d' % i, 'w').write(str(i))
    os.close(fd); run('umount', 'm'); run('dd', 'if=fs.img', 'of=' + r, 'bs=1M', 'seek=1', 'conv=notrunc', 'status=none'); run('rm', 'fs.img')
def check(name):
    try: return check1(name)
    except Exception as e: print('FAIL linux: %s %r' % (name, e)); return 1
    finally: subprocess.run('umount m; rm -f fs.img', shell=True, stderr=subprocess.DEVNULL)
def check1(name):
    v = VERSION[name]; bad = 0; run('dd', 'if=%s/%s.raw' % (D, name), 'of=fs.img', 'bs=1M', 'skip=1', 'status=none')
    size = os.stat('fs.img').st_size; os.truncate('fs.img', size - (1 << 20))
    p = subprocess.run('e2fsck -fn fs.img', shell=True, capture_output=True, text=True, errors='replace'); print('%s linux: %s e2fsck %d' % ('FAIL' if p.returncode else 'OK  ', name, p.returncode))
    if p.returncode: bad += 1; print('\n'.join(p.stdout.splitlines()[:25]))
    run('mount', '-o', 'loop', 'fs.img', 'm'); fd = os.open('m', os.O_RDONLY); locked = set(os.listdir('m/private')); [addkey(fd, v, k) for k in KEYS]
    want = {}
    for l in open('m/normal/expected.txt', encoding='utf-8-sig').read().splitlines(): h, q = l.split('  ', 1); want[q] = h
    if any('/storm/' in q for q in want) is False: print('no storm files')
    got = {}
    for top in ('private', 'second', 'normal'):
        for r, ds, fs in os.walk('m/' + top):
            for n in ds + fs:
                q = r + '/' + n
                try: got[q[2:]] = 'link>' + os.readlink(q) if os.path.islink(q) else 'dir' if os.path.isdir(q) else sha(open(q, 'rb').read())
                except OSError as e: got[q[2:]] = str(e)
    got.pop('normal/expected.txt', 0); got = {q: h for q, h in got.items() if q in want or '/storm/' not in q}; diff = [(q, want.get(q, 'not in Windows'), got.get(q, 'not in Linux')) for q in sorted(set(want) | set(got)) if want.get(q) != got.get(q)]
    print('%s linux: %s %d files, links and directories, %d differ' % ('FAIL' if diff else 'OK  ', name, len(got), len(diff))); [print('    ', *d) for d in diff[:15]]; bad += bool(diff)
    clear = locked & set(os.listdir('m/private')); print('%s linux: %s names readable without the key: %d' % ('FAIL' if clear else 'OK  ', name, len(clear))); bad += bool(clear)
    nonces = []
    raw = open('fs.img', 'rb').read(); leak = raw.count(b'SECRET-MARK-IN-CLEAR'); print('%s linux: %s data in clear on the disk: %d' % ('FAIL' if leak else 'OK  ', name, leak)); bad += bool(leak)
    try: c = os.getxattr('m/private/linux/old.bin', 'user.color')
    except OSError as e: c = str(e)
    print('%s linux: %s attribute %s' % ('OK  ' if c == b'red' else 'FAIL', name, c)); bad += c != b'red'
    # Linux goes on with what Windows wrote
    try:
        for q in [q for q in want if q.startswith('private/') and len(want[q]) == 64][:200]:
            with open('m/' + q, 'r+b') as f: b = f.read(); f.seek(0, 2); f.write(b'more'); f.flush(); os.fsync(f.fileno())
            if open('m/' + q, 'rb').read() != b + b'more': bad += 1; print('FAIL linux: append', q)
        os.mkdir('m/private/from linux'); [open('m/private/from linux/%d' % i, 'w').write('x') for i in range(500)]
    except OSError as e: bad += 1; print('FAIL linux: %s write: %s' % (name, e))
    os.close(fd); run('umount', 'm'); p = subprocess.run('e2fsck -fn fs.img', shell=True, capture_output=True, text=True, errors='replace'); print('%s linux: %s e2fsck after Linux wrote %d' % ('FAIL' if p.returncode else 'OK  ', name, p.returncode)); bad += bool(p.returncode)
    os.remove('fs.img'); return bad
if sys.argv[1] == 'make': make('V2', 4096, 3, 400, ''); make('V1', 4096, 0, 400, ',^metadata_csum'); make('SMALL', 1024, 1, 300, ''); make('BLOCKS', 4096, 3, 300, ',^extent,^64bit,^flex_bg')
else: sys.exit(1 if check(sys.argv[3]) else 0)
