# mkdisk.py DIR : ext4 volumes with encrypted directories (fscrypt), NAME.txt lists what Linux reads in them with the key
import fcntl, hashlib, os, random, struct, subprocess, sys
D = sys.argv[1]; run = lambda *a: subprocess.run(a, check=True); os.makedirs(D, exist_ok=True); os.makedirs('m', exist_ok=True); random.seed(7)
KEYS = [bytes(range(64)), bytes(range(100, 164)), bytes(range(200, 232))]
def addkey(fd, v, key):
    if v == 2: a = bytearray(struct.pack('<II32sII8I', 2, 0, b'\0' * 32, len(key), 0, *[0] * 8) + key)
    else: kid = hashlib.sha512(hashlib.sha512(key).digest()).digest()[:8]; a = bytearray(struct.pack('<II8s24sII8I', 1, 0, kid, b'\0' * 24, len(key), 0, *[0] * 8) + key)
    fcntl.ioctl(fd, (3 << 30) | (80 << 16) | (ord('f') << 8) | 23, a, True); return bytes(a[8:24]) if v == 2 else kid
def policy(d, v, kid, pad):
    os.makedirs(d); f = os.open(d, os.O_RDONLY); fcntl.ioctl(f, (2 << 30) | (12 << 16) | (ord('f') << 8) | 19, struct.pack('<BBBB4s16s', 2, 1, 4, pad, b'\0' * 4, kid) if v == 2 else struct.pack('<BBBB8s', 0, 1, 4, pad, kid)); os.close(f)
def put(p, b): open(p, 'wb').write(b)
def fill(d, bs):
    for n in list(range(1, 50, 3)) + [100, 143, 200, 239, 240, 254, 255]:   # length of the names
        put('%s/%s' % (d, ''.join(random.choice('abcdefghijkl XYZ_0123456789') for _ in range(n - 1)).strip().ljust(n - 1, 'q') + 'z'), os.urandom(random.choice([0, 1, 15, 16, 17, bs - 1, bs, bs + 1, 3 * bs + 7, 20000])))
    for n in ('Été à la plage.txt', '日本語のファイル.txt', 'photo 😀.jpg', 'UPPER.TXT'): put(d + '/' + n, n.encode() * 500)
    for i in (511, 512, 513, 65535, 65536, 65537, 300001): put('%s/size%d.bin' % (d, i), os.urandom(i))
    os.makedirs(d + '/sub/deeper/last'); put(d + '/sub/deeper/last/end.bin', os.urandom(12345)); os.mkdir(d + '/empty')
    os.mkdir(d + '/many')                                                      # with an index
    for i in range(1500): put('%s/many/file number %d of many.txt' % (d, i), b'%d' % i)
    a = open(d + '/fragments.bin', 'wb'); b = open(d + '/other.bin', 'wb')
    for i in range(150):
        for f in (a, b): f.write(os.urandom(random.randrange(1, 40000))); f.flush(); os.fsync(f.fileno())
    a.close(); b.close(); put(d + '/big.bin', os.urandom(30 << 20))
    with open(d + '/holes.bin', 'wb') as f:
        for i in range(0, 400, 2): f.seek(i * bs); f.write(os.urandom(bs)); i % 40 or (f.flush(), os.fsync(f.fileno()))
        f.truncate(450 * bs + 100)
    with open(d + '/reserved.bin', 'wb') as f: os.posix_fallocate(f.fileno(), 0, 900000); f.seek(100000); f.write(os.urandom(50000))
    os.symlink('big.bin', d + '/link to big'); os.symlink('sub/deeper/last/end.bin', d + '/long link'); os.symlink('sub/deeper', d + '/link to a directory')
    os.symlink('./' * 60 + 'sub/deeper/last/end.bin', d + '/very long link'); os.symlink('nothing here', d + '/broken link')
def disk(name, v, bs, pad, mb):
    run('rm', '-f', 'fs.img'); run('truncate', '-s', '%dM' % mb, 'fs.img'); run('mkfs.ext4', '-q', '-F', '-b', str(bs), '-L', name, '-O', 'encrypt,^metadata_csum_seed,^orphan_file', 'fs.img'); run('mount', '-o', 'loop', 'fs.img', 'm')
    fd = os.open('m', os.O_RDONLY); ids = [addkey(fd, v, k) for k in KEYS[:2]]
    policy('m/private', v, ids[0], pad); policy('m/second', v, ids[1], pad); fill('m/private', bs)
    if v == 2: policy('m/short key', v, addkey(fd, v, KEYS[2]), pad); put('m/short key/s.bin', os.urandom(5000))
    put('m/second/other key.bin', os.urandom(5000)); put('m/normal.bin', os.urandom(100000)); put('m/private/moved out.bin', os.urandom(77777)); os.rename('m/private/moved out.bin', 'm/moved out.bin')
    run('sync'); out = []
    for r, ds, fs in os.walk('m/private'):
        for n in ds + fs:
            p = r + '/' + n; q = p[2:]
            if os.path.islink(p) and not os.path.exists(p): out.append('broken  ' + q)
            elif os.path.isdir(p): out.append(('dirlink' if os.path.islink(p) else 'dir') + '  ' + q)
            else: out.append(hashlib.sha256(open(p, 'rb').read()).hexdigest() + '  ' + q)
    for q in ('second/other key.bin', 'normal.bin', 'moved out.bin') + (('short key/s.bin',) if v == 2 else ()): out.append(hashlib.sha256(open('m/' + q, 'rb').read()).hexdigest() + '  ' + q)
    open(name + '.txt', 'w', encoding='utf-8').write('\n'.join(out) + '\n')
    subprocess.run('filefrag m/private/fragments.bin m/private/holes.bin; ls m/private | wc -l', shell=True); os.close(fd); run('umount', 'm')
    r = '%s/%s.raw' % (D, name); run('truncate', '-s', '%dM' % (mb + 2), r); subprocess.run(['sfdisk', '-q', r], input=b'2048,%d,7' % (mb * 2048), check=True); run('dd', 'if=fs.img', 'of=' + r, 'bs=1M', 'seek=1', 'conv=notrunc', 'status=none'); run('rm', 'fs.img')
disk('V2', 2, 4096, 3, 200); disk('V1', 1, 4096, 0, 200); disk('SMALL', 2, 1024, 1, 200)
