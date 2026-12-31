# The short run "blocks-only", included by run.py: freed blocks and attributes on full volumes, noncached writes that make
# a file longer, and a disk that loses its cache and refuses everything for a while (nbd.py). cuts.py examines the logs.
import collections, random, nbd
usb = []; EXT3 = ['-O', '^extents,^64bit,^metadata_csum']
sata = [('FRN4', ['-O', '^has_journal']), ('FRJ4', []), ('FRN3', ['-O', '^extents,^64bit,^metadata_csum,^has_journal']), ('FRJ3', EXT3)]
cuts = [('CUT4', []), ('CUT3', EXT3), ('APP4', []), ('APP3', EXT3)]
def full_disk(serial, sig, opts):
    b = bytearray(lzma.open('disks/E4.raw.xz').read()); b[440:444] = struct.pack('<I', 0x5E570000 + sig); r = sh('python3', 'mk.py', W + '/new', *opts); print(serial, r.stdout[:1500], r.stderr); assert r.returncode == 0
    b[1 << 20:49 << 20] = open(W + '/new', 'rb').read(); open('%s/%s.raw' % (W, serial), 'wb').write(b)
for i, (s, o) in enumerate(sata + cuts): full_disk(s, i + 1, o)
lossy = {}
for i, (s, m) in enumerate((('REF4', 'E4'), ('REF3', 'E3'))):
    disk(s, m, 60 + i); shutil.copy('%s/%s.raw' % (W, s), '%s/%s.start' % (W, s)); lossy[s] = nbd.Disk('%s/%s.raw' % (W, s), '%s/%s.log' % (W, s), 0)
def recycle(l, g, mode, serial=None):
    """Deletes a file in many pieces, then writes other files that need all of its blocks."""
    res = []; say('delete g%d' % g, do('delete', '%s:\\g\\g%d' % (l, g), quiet=True))
    for j in range((1500 if g == 9 else 400) // 41):
        f, seed, n = 'n%d-%d' % (g, j), g * 50 + j, 40 * 4096 - 7; r = do('write', '%s:\\%s' % (l, f), seed, n, mode, quiet=True)
        if r != 'ok': say('write', f, r); continue
        res.append((f, seed, n))
        if serial: mark(serial, f, seed, n)
    return res
def compare(serial, files):
    """Reads the files and the attributes on the disk with Linux."""
    p = '%s/%s.img' % (W, serial); m = W + '/mp'; part('%s/%s.raw' % (W, serial), p); r, res = check(p); print(r.stdout[-2500:] if r.returncode else ''); os.makedirs(m, exist_ok=True)
    x = sh('mount', '-o', 'loop,ro,noload', p, m); assert x.returncode == 0, x.stderr; wrong = 0; absent = 0; blocks = []
    for f, seed, n in files:
        if not os.path.exists(m + '/' + f): absent += 1; continue
        got = open(m + '/' + f, 'rb').read(); want = data(seed, n)
        if got != want:
            wrong += 1; d = [k for k in range(0, n, 4096) if got[k:k + 4096] != want[k:k + 4096]]; blocks += ['%s block %d (%d different) starts with %s' % (f, d[0] // 4096, len(d), got[d[0]:d[0] + 8].hex())] if d else ['%s size %d' % (f, len(got))]
    big = bytes(range(33, 123)) * 33; ea = []
    for i in range(1, 9):
        for k, v in (('s', big), ('u', big[:-4] + b'%04d' % i)):
            q = '%s/x/%s%d' % (m, k, i); new = k + str(i) in ('s2', 'u3')
            if k + str(i) in ('s1', 'u1', 'u2'): continue
            try: names = sorted(os.listxattr(q)); ok = (os.getxattr(q, 'user.big') == v) + (not new or os.getxattr(q, 'user.NEW') == b'value') == 2
            except OSError as e: names = [e.strerror]; ok = False
            if not ok: ea.append('%s%d WRONG %s' % (k, i, names))
    sh('umount', m); os.remove(p); [print('   ', b) for b in blocks[:20]]
    rec('compare ' + serial, 'e2fsck=%d %s files=%d wrong=%d absent=%d attributes: %s' % (r.returncode, res, len(files), wrong, absent, ea or 'all right'))
def freed(serial, l):
    attach(serial, l); files = [x for g in range(1, 10) for x in recycle(l, g, 'close')]; time.sleep(20); say('read back by Windows, different:', sum(do('read', '%s:\\%s' % (l, f), s, n, quiet=True) != 'same' for f, s, n in files), 'of', len(files))
    rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, files)
def attributes(serial, l):
    attach(serial, l)
    for f in ('s1', 'u1', 'u2'): say('delete', f, do('delete', '%s:\\x\\%s' % (l, f)))
    for f in ('s2', 'u3'): say('new attribute', f, do('setea', '%s:\\x\\%s' % (l, f), 'NEW', 'value'))
    say('truncate', do('write', l + ':\\x\\u4', 24, 300, 'close')); rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, [])
def cutfreed(serial, l):
    attach(serial, l); files = [x for g in range(1, 9) for x in recycle(l, g, 'keep', serial)]
    for f, _, _ in files: do('close', '%s:\\%s' % (l, f), quiet=True)
    rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, files)
def grow(serial, l):
    """Files that get longer, without the cache and with it, in blocks that had the data of a deleted file, while small files are flushed."""
    attach(serial, l); B = 16384; N = 40; res = collections.Counter(); files = []
    for g in range(1, 9):
        do('delete', '%s:\\g\\g%d' % (l, g), quiet=True); a, b = 'nocache%d' % g, 'cached%d' % g
        mark(serial, a, 300 + g, -N * B); mark(serial, b, 400 + g, -N * B); j = start('append', '%s:\\%s' % (l, a), 300 + g, N); k = start('write', '%s:\\%s' % (l, b), 400 + g, N * B, 'close')
        for i in range(8):
            f = 'k%d-%d' % (g, i); r = do('write', '%s:\\%s' % (l, f), 500 + 10 * g + i, 3000 + i, 'keep', quiet=True); res[r] += 1
            if r == 'ok': mark(serial, f, 500 + 10 * g + i, 3000 + i); files.append((f, 500 + 10 * g + i, 3000 + i))
        for f, s, r in ((a, 300, wait(j, 60, 'append')), (b, 400, wait(k, 60, 'write'))):
            res[f[:-1] + ' ' + r] += 1
            if r == 'ok': files.append((f, s + g, N * B))
    rec('grow ' + serial, dict(res))
    for f, _, _ in files:
        if f[0] == 'k': do('close', '%s:\\%s' % (l, f), quiet=True)
    rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, files)
def refused(serial, l):
    """The disk loses what was not flushed, refuses everything for a while, then works again. What was flushed must stay, also after a power cut."""
    attach(serial, l); D = lossy[serial]; rnd = random.Random(serial); files = []; tot = collections.Counter()
    for i in range(10):
        do('mkdir', '%s:\\r%d' % (l, i)); j = start('load', l + ':', 8, 2, 0); res = {'before': collections.Counter(), 'refused': collections.Counter(), 'after': collections.Counter()}; a = 2 + rnd.random(); b = a + rnd.choice((.05, .3, 1, 2)); t = time.time(); k = 0; off = 0
        while time.time() - t < 8:
            now = time.time() - t
            if off == 0 and now > a: D.refuse(); off = 1
            if off == 1 and now > b: D.accept(); off = 2
            when = ('before', 'refused', 'after')[off]; f = 'r%d\\f%d' % (i, k); n = 1000 + 777 * (k % 20); r = do('write', '%s:\\%s' % (l, f), 600 + k, n, 'keep', t=60, quiet=True); res[when][r[:70]] += 1; k += 1
            if r == 'ok': mark(serial, f.replace('\\', '/'), 600 + k - 1, n); files.append((f, 600 + k - 1, n)); do('close', '%s:\\%s' % (l, f), quiet=True)
            time.sleep(.03)
        if off == 1: D.accept()
        x = wait(j, 100, 'load'); y = do('dismount', l, t=120); w = [do('read', '%s:\\%s' % (l, f), s, n, quiet=True) for f, s, n in files[-60:]]; bad = [z for z in w if z != 'same']; tot['wrong'] += len(bad)
        rec('round %d %s' % (i, serial), 'refused for %.2f s; %s; load: %s; %s; flushed files read back: %d, wrong %d %s' % (b - a, {q: dict(v) for q, v in res.items()}, x[:160], y, len(w), len(bad), bad[:1]))
    rec('refused ' + serial, 'requests refused: %d writes, %d flushes; writes lost with the cache: %d; flushed files wrong: %d' % (*D.refused, D.lost, tot['wrong'])); rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, [(f.replace('\\', '/'), s, n) for f, s, n in files])
def blocks():
    for (s, _), l in zip(sata, 'PQRS'): scenario('attributes ' + s, attributes, s, l)
    for s, l in zip(lossy, 'KL'): scenario('refused ' + s, refused, s, l)
    for s, l in (('APP4', 'X'), ('APP3', 'W')): scenario('grow ' + s, grow, s, l)
    for (s, _), l in zip(sata, 'PQRS'): scenario('freed ' + s, freed, s, l)
    for s, l in (('CUT4', 'Z'), ('CUT3', 'B')): scenario('cut ' + s, cutfreed, s, l)
