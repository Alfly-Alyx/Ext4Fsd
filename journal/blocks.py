# The short run "blocks-only", included by run.py: freed blocks and attributes on full volumes, noncached writes that make
# a file longer, and a disk that loses its cache and refuses everything for a while (nbd.py). cuts.py examines the logs.
import collections, random, threading, nbd
usb = []; EXT3 = ['-O', '^extents,^64bit,^metadata_csum']; EXT2 = ['-O', '^extents,^64bit,^metadata_csum,^has_journal']
sata = [('FRN4', ['-O', '^has_journal']), ('FRJ4', []), ('FRN3', ['-O', '^extents,^64bit,^metadata_csum,^has_journal']), ('FRJ3', EXT3)]
cuts = [('CUT4', []), ('CUT3', EXT3), ('APP4', []), ('APP3', EXT3), ('FUL4', []), ('FUL3', EXT3), ('LAT4', []), ('LAT3', EXT3), ('SPL4', []), ('HOL3', EXT3), ('APP2', EXT2), ('SHR4', []), ('SHR3', EXT3), ('SHR2', EXT2)]
ONLY = open('blocks-only').read().split() # the disks to use, all of them if the file is empty
sata, cuts = [[x for x in y if not ONLY or x[0] in ONLY] for y in (sata, cuts)]
def full_disk(serial, sig, opts):
    b = bytearray(lzma.open('disks/E4.raw.xz').read()); b[440:444] = struct.pack('<I', 0x5E570000 + sig); r = sh('env', 'PIECE=%d' % (5 if serial.startswith('LAT') else 1), *(['SPLIT=1'] if serial[:3] in ('SPL', 'HOL') else []), 'python3', 'mk.py', W + '/new', *opts); print(serial, r.stdout[:1500], r.stderr); assert r.returncode == 0
    b[1 << 20:49 << 20] = open(W + '/new', 'rb').read(); open('%s/%s.raw' % (W, serial), 'wb').write(b)
for i, (s, o) in enumerate(sata + cuts): full_disk(s, i + 1, o)
lossy = {}
for i, (s, m) in enumerate(x for x in (('REF4', 'E4'), ('REF3', 'E3')) if not ONLY or x[0] in ONLY):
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
def compare(serial, files, parts=(), scattered=()):
    """Reads the files and the attributes on the disk with Linux."""
    p = '%s/%s.img' % (W, serial); m = W + '/mp'; part('%s/%s.raw' % (W, serial), p); r, res = check(p); print(r.stdout[-2500:] if r.returncode else ''); os.makedirs(m, exist_ok=True)
    x = sh('mount', '-o', 'loop,ro,noload', p, m); assert x.returncode == 0, x.stderr; wrong = 0; absent = 0; blocks = []
    for f, seed, n in files:
        if not os.path.exists(m + '/' + f): absent += 1; continue
        got = open(m + '/' + f, 'rb').read(); want = n if isinstance(n, bytes) else data(seed, n); n = len(want)
        if got != want:
            wrong += 1; d = [k for k in range(0, n, 4096) if got[k:k + 4096] != want[k:k + 4096]]; blocks += ['%s block %d (%d different) starts with %s' % (f, d[0] // 4096, len(d), got[d[0]:d[0] + 8].hex())] if d else ['%s size %d' % (f, len(got))]
    for f, off, seed, n in parts: # written inside a longer file
        got = open(m + '/' + f, 'rb').read()[off:off + n]; d = [k for k in range(0, n, 4096) if got[k:k + 4096] != data(seed, n)[k:k + 4096]]; wrong += bool(d)
        if d: blocks.append('%s at %d: %d of %d blocks different, the first starts with %s' % (f, off, len(d), n // 4096, got[d[0]:d[0] + 8].hex()))
    for f, size, seed in scattered: # all of the file: what was written, and zeros between
        got = open(m + '/' + f, 'rb').read(); want = bytearray(size)
        for k, off in enumerate(range(0, size - 16384, 8192)): off += 1024 * (k % 5) + 100; want[off:off + 3000] = data(seed + k, 3000)
        d = [k for k in range(0, size, 1024) if got[k:k + 1024] != want[k:k + 1024]]; wrong += bool(d)
        if d: blocks.append('%s: %d of %d blocks different, the first (%d) has %s, not %s' % (f, len(d), size // 1024, d[0] // 1024, got[d[0]:d[0] + 1024].strip(b'\0')[:8].hex() or 'zeros', want[d[0]:d[0] + 1024].strip(b'\0')[:8].hex() or 'zeros'))
    big = bytes(range(33, 123)) * 33; ea = []
    for i in range(1, 9):
        for k, v in (('s', big), ('u', big[:-4] + b'%04d' % i)):
            q = '%s/x/%s%d' % (m, k, i); new = k + str(i) in ('s2', 'u3')
            if k + str(i) in ('s1', 'u1', 'u2'): continue
            try: names = sorted(os.listxattr(q)); ok = (os.getxattr(q, 'user.big') == v) + (not new or os.getxattr(q, 'user.NEW') == b'value') == 2
            except OSError as e: names = [e.strerror]; ok = False
            if not ok and serial.startswith('FR'): ea.append('%s%d WRONG %s' % (k, i, names))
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
def shorter(serial, l):
    """Files that are on the disk get shorter, then longer, or their data is replaced, while small files are flushed: never the old data after the new end."""
    attach(serial, l); rnd = random.Random(serial); res = collections.Counter(); files = []
    for g in range(1, 5): do('delete', '%s:\\g\\g%d' % (l, g), quiet=True)
    for g in range(12):
        todo = []
        for k, mode in enumerate(('size', 'write', 'new')):
            n = rnd.randint(20000, 60000); cut = 0 if mode == 'new' else rnd.randint(1, n - 1); to = cut + rnd.randint(1, 4000 if g % 2 else 30000); to += to == n; seed = 1000 + 10 * g + k
            f = 'short_%s_%d_%d_%d_%d' % (mode, g, n, cut, to); r = do('write', '%s:\\%s' % (l, f), seed, n, 'keep', quiet=True); res['before ' + r[:60]] += 1
            if r == 'ok': do('close', '%s:\\%s' % (l, f), quiet=True); mark(serial, f, seed, -to); todo.append((f, seed, n, cut, to, mode))
        jobs = [(t, start('shorter', '%s:\\%s' % (l, t[0]), t[1] + 100, t[3], t[4], t[5])) for t in todo]
        for i in range(4):
            f = 'k%d-%d' % (g, i); r = do('write', '%s:\\%s' % (l, f), 500 + 10 * g + i, 3000 + i, 'keep', quiet=True); res[r[:60]] += 1
            if r == 'ok': mark(serial, f, 500 + 10 * g + i, 3000 + i); files.append((f, 500 + 10 * g + i, 3000 + i)); do('close', '%s:\\%s' % (l, f), quiet=True)
        for (f, seed, n, cut, to, mode), j in jobs:
            r = wait(j, 60, 'shorter'); res[mode + ' ' + r[:60]] += 1
            if r == 'ok': files.append((f, 0, data(seed, n)[:cut] + (bytes(to - cut) if mode == 'size' else bytes(x | 1 for x in data(seed + 100, to)[cut:]))))
    rec('shorter ' + serial, dict(res)); rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, files)
def full(serial, l):
    """A volume without free blocks: what fails must leave nothing behind, and work again when there is space."""
    attach(serial, l); files = []; short = lambda r: r[:60]
    def fill(tag):
        n = 0
        while n < 600 and (r := do('write', '%s:\\%s%d' % (l, tag, n), 700 + n, 4096, 'close', quiet=True)) == 'ok': files.append(('%s%d' % (tag, n), 700 + n, 4096)); n += 1
        rec('filled ' + serial, '%d small files, then %s' % (n, short(r)))
    def nothing(tag):
        rec('no space ' + serial, str({k: short(do(*c, quiet=True)) for k, c in (('big file', ('write', '%s:\\big%s' % (l, tag), 1, 600000, 'close')), ('empty file', ('write', '%s:\\empty%s' % (l, tag), 1, 0, 'close')),
            ('directory', ('mkdir', '%s:\\d%s' % (l, tag))), ('is it there', ('isdir', '%s:\\d%s' % (l, tag))), ('file in it', ('write', '%s:\\d%s\\f' % (l, tag), 1, 100, 'close')), ('reserve', ('reserve', '%s:\\res%s' % (l, tag), 400000, 2, 100)))}))
    nothing('a'); fill('m'); nothing('b'); j = start('load', l + ':', 8, 2, 0); time.sleep(4); do('delete', l + ':\\g\\g1', quiet=True); rec('load ' + serial, wait(j, 90, 'load')[:200])
    do('delete', l + ':\\g\\g2', quiet=True); rec('space again ' + serial, str([short(do('mkdir', l + ':\\dz')), do('isdir', l + ':\\dz'), do('reserve', l + ':\\resz', 400000, 2, 5000)])); files.append(('resz', 2, 5000))
    for i in range(30):
        r = do('write', '%s:\\dz\\z%d' % (l, i), 800 + i, 3000 + i, 'keep', quiet=True)
        if r == 'ok': mark(serial, 'dz/z%d' % i, 800 + i, 3000 + i); files.append(('dz/z%d' % i, 800 + i, 3000 + i)); do('close', '%s:\\dz\\z%d' % (l, i), quiet=True)
        else: say('z%d' % i, r)
    fill('q'); nothing('c'); rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, files)
def late(serial, l):
    """Data accepted by the cache, then other files take all the space, then the data is written to the disk."""
    attach(serial, l); files = []; parts = []; rec('fill ' + serial, do('fill', l + ':\\a'))
    for k in range(4):
        do('delete', '%s:\\g\\g%d' % (l, k + 1), quiet=True); r = []; names = ['late%d-%d' % (k, i) for i in range(6)]
        for i, f in enumerate(names): r.append(do('late', '%s:\\%s' % (l, f), 900 + 10 * k + i, 20, 8, quiet=True))
        h = do('patch', l + ':\\x\\hole', (100 + 200 * k) * 4096 + 1000, 950 + k, 30 * 4096, quiet=True); f = do('fill', '%s:\\b%d' % (l, k), quiet=True)
        s = [do('sync', '%s:\\%s' % (l, x), 8 * 4096, quiet=True)[:70] for x in names]; t = do('sync', l + ':\\x\\hole', -1, quiet=True)[:70]
        rec('late %d %s' % (k, serial), 'accepted: %s, in a hole: %s; filled: %s; flushed: %s, in a hole: %s' % (dict(collections.Counter(x[:60] for x in r)), h[:60], f, dict(collections.Counter(s)), t))
        files += [(x, 900 + 10 * k + i, 8 * 4096) for i, x in enumerate(names) if r[i] == 'ok']
        if h == 'ok': parts.append(('x/hole', (100 + 200 * k) * 4096 + 1000, 950 + k, 30 * 4096))
    rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, files, parts)
def split(serial, l):
    """Many small writes in the cache, inside files that Linux reserved, on a volume that has less free blocks than the extents need."""
    attach(serial, l); files = [('s%d' % i, (5 if i == 5 else 6) << 20, 1000 * i) for i in range(1, 6)]
    r = [do('scatter', '%s:\\%s' % (l, f), n, s, quiet=True)[:70] for f, n, s in files]; t = [do('sync', '%s:\\%s' % (l, f), -1, quiet=True, t=120)[:70] for f, _, _ in files]
    rec('split ' + serial, 'accepted: %s; flushed: %s' % (r, t)); rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, [], (), files)
def holes(serial, l):
    """Blocks of 1 KiB: one block in a hole of five files, then no space for the other blocks of the same pages."""
    attach(serial, l); files = ['hole%d' % i for i in range(1, 6)]; r = [do('patch', '%s:\\%s' % (l, f), 5 * 1024, 300 + i, 1024, quiet=True)[:70] for i, f in enumerate(files)]; a = do('fill', l + ':\\a', quiet=True)
    t = [do('sync', '%s:\\%s' % (l, f), -1, quiet=True, t=120)[:70] for f in files]; rec('holes ' + serial, 'accepted: %s; filled: %s; flushed: %s' % (r, a, t))
    rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, [], [(f, 5 * 1024, 300 + i, 1024) for i, f in enumerate(files) if r[i] == 'ok'])
def refused(serial, l):
    """The disk loses what was not flushed and refuses everything until a program gets an error (Windows does the requests again
    for some seconds first), then works again. What was flushed must stay, also after a power cut."""
    attach(serial, l); D = lossy[serial]; rnd = random.Random(serial); files = []; tot = collections.Counter()
    for i in range(10):
        do('mkdir', '%s:\\r%d' % (l, i)); j = start('load', l + ':', 12, 2, 0); res = {'before': collections.Counter(), 'refused': collections.Counter(), 'after': collections.Counter()}; k = 0; off = 0; t0 = time.time(); a = 2 + rnd.random(); t1 = seen = end = None; wait_more = 0
        ps("Get-Date -Format o | Set-Content C:\\t\\since")
        while end is None or time.time() < end:
            now = time.time()
            if off == 0 and now - t0 > a: D.refuse(); off = 1; t1 = now; limit = threading.Timer(60, D.accept); limit.start() # Windows can try one request again for longer than do() waits
            if off == 1 and (seen and now > seen + wait_more or now > t1 + 60): limit.cancel(); D.accept(); off = 2; end = time.time() + 4; t2 = time.time()
            when = ('before', 'refused', 'after')[off]; f = 'r%d\\f%d' % (i, k); n = 1000 + 777 * (k % 20); r = do('write', '%s:\\%s' % (l, f), 600 + k, n, 'keep', t=120, quiet=True); res[when][r[:70]] += 1; k += 1
            if r == 'ok': mark(serial, f.replace('\\', '/'), 600 + k - 1, n); files.append((f, 600 + k - 1, n)); do('close', '%s:\\%s' % (l, f), quiet=True)
            elif off == 1 and not seen: seen = time.time(); wait_more = rnd.random()
            time.sleep(.03)
        x = wait(j, 150, 'load'); ev = ps("Get-WinEvent -FilterHashtable @{LogName='System'; StartTime=[datetime](Get-Content C:\\t\\since)} -EA SilentlyContinue | Group ProviderName, Id | % { \"$($_.Count)x $($_.Name)\" }")
        y = do('dismount', l, t=120); w = [do('read', '%s:\\%s' % (l, f), s, n, quiet=True) for f, s, n in files[-60:]]; bad = [z for z in w if z != 'same']; tot['wrong'] += len(bad); tot['seen'] += bool(seen)
        z = do('write', '%s:\\r%d\\again' % (l, i), 5, 5000, 'close', quiet=True)
        rec('round %d %s' % (i, serial), 'refused for %.1f s, first error after %s s; %s; load: %s; events: %s; %s; flushed files read back: %d, wrong %d %s; write after mounting again: %s' % (t2 - t1, seen and round(seen - t1, 1), {q: dict(v) for q, v in res.items()}, x[:160], re.sub(r'\s+', ' ', ev)[:200], y, len(w), len(bad), bad[:1], z))
    rec('refused ' + serial, 'rounds with an error: %d of 10; requests refused: %d writes, %d flushes; writes lost with the cache: %d; flushed files wrong: %d' % (tot['seen'], *D.refused, D.lost, tot['wrong'])); rec('dismount ' + serial, do('dismount', l, t=120)); compare(serial, [(f.replace('\\', '/'), s, n) for f, s, n in files])
def blocks():
    # Windows gives the first letters to the disks by itself
    for (s, _), l in zip(sata, 'PQRS'): scenario('attributes ' + s, attributes, s, l)
    for s, l in zip(lossy, 'VU'): scenario('refused ' + s, refused, s, l)
    todo = dict(CUT4=('cut', cutfreed, 'Z'), CUT3=('cut', cutfreed, 'O'), APP4=('grow', grow, 'X'), APP3=('grow', grow, 'W'), FUL4=('full', full, 'T'), FUL3=('full', full, 'Y'), LAT4=('late', late, 'R'), LAT3=('late', late, 'S'), SPL4=('split', split, 'U'), HOL3=('holes', holes, 'N'), APP2=('grow', grow, 'Q'), SHR4=('shorter', shorter, 'P'), SHR3=('shorter', shorter, 'T'), SHR2=('shorter', shorter, 'Z'))
    for s, _ in cuts[::-1]: n, f, l = todo[s]; scenario(n + ' ' + s, f, s, l)
    for (s, _), l in zip(sata, 'PQRS'): scenario('freed ' + s, freed, s, l)
