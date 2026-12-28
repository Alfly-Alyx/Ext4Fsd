# mkdisk.py DIR : ext4 with encrypted directories (fscrypt, policy version 2) and normal ones. LIVE was copied while Linux was using it
import fcntl, hashlib, os, shutil, struct, subprocess, sys
D = sys.argv[1]; run = lambda *a: subprocess.run(a, check=True)
KEY = bytes(range(64)); ADD = (3 << 30) | (80 << 16) | (ord('f') << 8) | 23; SET = (2 << 30) | (12 << 16) | (ord('f') << 8) | 19
os.makedirs(D, exist_ok=True); os.makedirs('m', exist_ok=True)
run('truncate', '-s', '100M', 'fs.img'); run('mkfs.ext4', '-q', '-F', '-L', 'CRYPT', '-O', 'encrypt,^metadata_csum_seed,^orphan_file', 'fs.img'); run('mount', '-o', 'loop', 'fs.img', 'm')
fd = os.open('m', os.O_RDONLY); a = bytearray(struct.pack('<II32sII8I', 2, 0, b'\0' * 32, 64, 0, *[0] * 8) + KEY); fcntl.ioctl(fd, ADD, a, True); ident = bytes(a[8:24])
for d in ('m/prive', 'm/clair/dedans'):
    os.makedirs(d); f = os.open(d, os.O_RDONLY); fcntl.ioctl(f, SET, struct.pack('<BBBB4s16s', 2, 1, 4, 0, b'\0' * 4, ident)); os.close(f)
    for i in range(30): open('%s/secret %d.bin' % (d, i), 'wb').write(os.urandom(2000 * i + 1))
os.mkdir('m/prive/sous'); os.symlink('clair/a0.bin', 'm/prive/lien')
# encrypted, with a readable name
os.rename('m/prive/secret 7.bin', 'm/sorti.bin'); os.rename('m/prive/lien', 'm/lien')
sums = []
for i in range(30):
    b = os.urandom(3001 * i); open('m/clair/a%d.bin' % i, 'wb').write(b); sums.append('%s  ./clair/a%d.bin' % (hashlib.sha256(b).hexdigest(), i))
os.symlink('clair/a3.bin', 'm/bon-lien'); open('m/sums.txt', 'w').write('\n'.join(sums) + '\n'); run('sync'); shutil.copy('fs.img', 'live.img'); os.close(fd); run('umount', 'm')
for n, i in (('CRYPT', 'fs.img'), ('LIVE', 'live.img')):
    r = '%s/%s.raw' % (D, n); run('truncate', '-s', '102M', r); subprocess.run(['sfdisk', '-q', r], input=b'2048,204800,7', check=True); run('dd', 'if=' + i, 'of=' + r, 'bs=1M', 'seek=1', 'conv=notrunc', 'status=none')
