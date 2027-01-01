"""cuts.py DISK... : power cuts at many moments of a resize, from the writes that Windows really made (QEMU blklogwrites).
Everything before the last flush is on the disk. After it, any part of the writes can be missing. Then e2fsck -fy, and all files are compared."""
import concurrent.futures as cf, collections, os, random, struct, subprocess, sys, tempfile
W = os.environ.get('W', '/mnt/w'); S = '/dev/shm/cuts'; os.makedirs(S, exist_ok=True); CUTS = 50; failed = False
def sh(*c, **k): return subprocess.run(c, capture_output=True, text=True, errors='replace', **k)
def entries(f):
    with open(f, 'rb') as g:
        magic, ver, n, ss = struct.unpack('<QQQL', g.read(28)); assert magic == 0x6a736677736872, hex(magic); g.seek(ss)
        for i in range(n):
            h = g.read(ss)
            if len(h) < 32: return
            sec, ns, fl, dl = struct.unpack('<QQQQ', h[:32]); yield i, sec * ss, fl, b'' if fl & 4 or not ns else g.read(ns * ss)
def test(p, name):
    """The partition is copied to a file of its own: e2fsck forgets "?offset=" when it opens the image again after the journal."""
    x = sh('sfdisk', '-d', p); part = [l for l in x.stdout.splitlines() if 'start=' in l]; q = p + '.part'
    n = int(part[0].split('size=')[1].split(',')[0]) * 512 if part else None
    with open(p, 'rb') as f, open(q, 'wb') as g:
        f.seek(1048576); g.write(f.read(n) if n else f.read())
    os.remove(p)
    a = sh('e2fsck', '-fn', q).returncode; r = sh('e2fsck', '-fy', q); m = tempfile.mkdtemp(); bad = -1
    if sh('mount', '-o', 'loop,ro', q, m).returncode == 0:
        y = sh('md5sum', '-c', '--quiet', 'all.md5', cwd=m); bad = sum(l.endswith('FAILED') or 'FAILED open' in l for l in y.stdout.splitlines()); bad = bad or (y.returncode and 9999); sh('umount', m)
    os.rmdir(m); os.remove(q); return name, len(part), a, r.returncode, bad, r.stdout[-400:] + (' '.join(l for l in y.stdout.splitlines() if 'FAILED' in l)[:120] if bad > 0 else '')
for disk in sys.argv[1:]:
    log = '%s/%s.log' % (W, disk); info = [(i, fl, len(d)) for i, _, fl, d in entries(log)]; writes = [i for i, fl, n in info if n]; fl = [i for i, f, n in info if f & 1]
    if not writes: print('FAIL %s: no writes' % disk); failed = True; continue
    rnd = random.Random(disk); want = set(rnd.sample(writes, min(CUTS, len(writes)))) | set(rnd.sample(fl, min(CUTS // 3, len(fl)))) | {writes[-1]}
    img = bytearray(open('%s/%s.start' % (W, disk), 'rb').read()); pend = []; res = []; jobs = collections.deque()
    def put(b, o, d): b[o:o + len(d)] = d
    with cf.ThreadPoolExecutor(4) as ex:
        for i, off, f, d in entries(log):
            if f & 1:
                for o, x in pend: put(img, o, x)
                pend = []
            if d: (put(img, off, d) if f & 2 else pend.append((off, d)))
            if i in want:
                for how in ('none', 'some', 'all') if pend else ('none',):
                    undo = []
                    for o, x in pend:
                        if how == 'all' or how == 'some' and rnd.random() < .5: undo.append((o, bytes(img[o:o + len(x)]))); put(img, o, x)
                    p = '%s/%s.%d.%s' % (S, disk, i, how); open(p, 'wb').write(img)
                    for o, x in reversed(undo): put(img, o, x)
                    while len(jobs) >= 5: res.append(jobs.popleft().result())
                    jobs.append(ex.submit(test, p, '%s write %d %s' % (disk, i, how)))
        res += [j.result() for j in jobs]
    lost = [r for r in res if r[4]]; unrep = [r for r in res if r[3] > 1]; tab = [r for r in res if r[1] != 1]; failed |= bool(lost)
    print('%s %s: %d writes, %d flushes, %d cuts | not clean before the repair %d | e2fsck could not repair %d | partition table not readable %d | cuts with lost or wrong files %d' % ('FAIL' if lost else 'OK  ', disk, len(writes), len(fl), len(res), sum(r[2] != 0 for r in res), len(unrep), len(tab), len(lost)))
    for r in (lost + tab)[:6]: print('   ', r[0], 'partitions %d, e2fsck before %d, repair %d, bad files %d' % r[1:5], r[5].replace('\n', ' ')[-250:])
sys.exit(failed)
