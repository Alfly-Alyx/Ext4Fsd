"""cuts.py DISK.raw.start LOG PARTITION_MB CLI FILES.txt : power cuts of a conversion, from the writes that Windows really made (blklogwrites).
All that is before the last flush is on the disk, after it any sector can be missing. Then the conversion is finished, by our code or by cryptsetup, and all files are compared."""
import collections, concurrent.futures as cf, os, random, struct, subprocess, sys, tempfile, threading
start, log, mb, cli, files = sys.argv[1:6]; mb = int(mb); CUTS = int(os.environ.get('CUTS', 40)); NODM = 'NODM' in os.environ; S = tempfile.mkdtemp(dir='/dev/shm'); PASS = 'premier-mot1'; files = os.path.abspath(files)
ONE = threading.Lock(); KEY = S + '/key'; open(KEY, 'w').write(PASS)
def sh(*c, **k): return subprocess.run(c, capture_output=True, text=True, errors='replace', **k)
def entries():
    with open(log, 'rb') as g:
        magic, ver, n, ss = struct.unpack('<QQQL', g.read(28)); assert magic == 0x6a736677736872, hex(magic); g.seek(ss)
        for i in range(n):
            h = g.read(ss)
            if len(h) < 32: return
            sec, ns, fl, dl = struct.unpack('<QQQQ', h[:32]); yield i, sec * 512, fl, b'' if fl & 4 or not ns else g.read(ns * ss)
def compare(dev):
    m = tempfile.mkdtemp(dir=S); r = sh('mount', '-o', 'ro', dev, m); bad = 9999
    if not r.returncode: y = sh('sha256sum', '-c', '--quiet', files, cwd=m); bad = len(y.stdout.splitlines()) or (y.returncode and 9998); sh('umount', m)
    os.rmdir(m); return bad
def loop(p, *a): return sh('losetup', '-f', '--show', *a, p).stdout.strip()
def test(p, name, other, began):
    l = loop(p, '-o', '1048576', '--sizelimit', str(mb << 20)); by = 'us'; note = ''
    try:
        st = int(sh(cli, 'state', l).stdout or -99); bad = compare(l) if st == 0 else 0
        if bad and not began:       # by the driver: a cut while the volume is mounted, that a repair has to solve
            was = bad; r = sh('e2fsck', '-fy', l); bad = compare(l)
            return name, 3, 'e2fsck', bad, 'mounted by the driver, %d files wrong before the repair, e2fsck %d: %s' % (was, r.returncode, r.stdout[-300:].replace('\n', ' '))
        if bad: return name, st, by, bad, 'ext4 was not intact: ' + sh('e2fsck', '-fn', l).stdout[-300:].replace('\n', ' ')
        if st == 1 and other:
            with ONE:       # cryptsetup locks by UUID, that all these copies share
                a = sh('cryptsetup', 'repair', '-q', '-d', KEY, l)
                b = sh('cryptsetup', 'reencrypt', '--resume-only', '-q', '-d', KEY, *(['--force-offline-reencrypt'] if NODM else []), l)
            by = 'cryptsetup'
            if sh(cli, 'state', l).stdout.strip() != '2': by = 'us, not cryptsetup'; note = (a.stderr + b.stderr).strip().replace('\n', ' ')
        if by != 'cryptsetup' and st != 2:
            r = sh(cli, 'encrypt', l, PASS)
            if r.returncode: return name, st, by, 9997, r.stderr
        if NODM: sh(cli, 'decrypt', l, PASS, p + '.dec'); d = loop(p + '.dec'); bad = compare(d); sh('losetup', '-d', d); os.remove(p + '.dec')
        else:
            n = 'c' + os.path.basename(p).replace('.', ''); r = sh('cryptsetup', 'open', '-d', KEY, l, n); bad = compare('/dev/mapper/' + n); note += r.stderr; sh('cryptsetup', 'close', n)
        return name, st, by, bad, note
    finally: sh('losetup', '-d', l); os.remove(p)
info = [(i, fl, len(d)) for i, _, fl, d in entries()]; writes = [i for i, fl, n in info if n]
if not writes: sys.exit('FAIL no writes in the log')
size = os.path.getsize(start); moved = (mb << 20) + 1048576 - (16 << 20)      # the first write of the conversion
first = min((i for i, o, fl, d in entries() if d and moved <= o < moved + (16 << 20)), default=None)
if first is None: sys.exit('FAIL the conversion is not in the log')
print('conversion from write %d, before it: %s' % (first, ' '.join('%d:%d+%d' % (i, o, len(d)) for i, o, fl, d in entries() if d and i < first)[:1500]))
rnd = random.Random(7); want = set(writes[:24:2]) | set(writes[-12::2]) | set(rnd.sample(writes, min(CUTS, len(writes)))); hdr = [i for i, o, fl, d in entries() if d and o == 1048576]; want |= set(rnd.sample(hdr, min(12, len(hdr))))
img = bytearray(open(start, 'rb').read()); pend = []; res = []; jobs = collections.deque(); count = 0
with cf.ThreadPoolExecutor(4) as ex:
    for i, off, f, d in entries():
        if f & 1:
            for o, x in pend: img[o:o + len(x)] = x
            pend = []
        if d:
            if f & 2: img[off:off + len(d)] = d
            else: pend.append((off, d))
        if i in want:
            how = ('none', 'some', 'all')[count % 3] if pend else 'none'; count += 1; q = bytearray(img)
            for o, x in pend:
                if how == 'all': q[o:o + len(x)] = x
                elif how == 'some':
                    for s in range(0, len(x), 512):
                        if rnd.random() < .5: q[o + s:o + s + 512] = x[s:s + 512]
            p = '%s/%d' % (S, i); open(p, 'wb').write(q); del q
            while len(jobs) >= 4: res.append(jobs.popleft().result())
            jobs.append(ex.submit(test, p, 'write %d %s' % (i, how), count % 2 == 0, i >= first))
    res += [j.result() for j in jobs]
lost = [r for r in res if r[3]]; by = collections.Counter((('ext4', 'begun', 'done', 'mounted')[r[1]] if 0 <= r[1] < 4 else 'state %d' % r[1], r[2]) for r in res)
print('%s cuts: %d writes, %d cuts, %d with lost files | %s' % ('FAIL' if lost else 'OK  ', len(writes), len(res), len(lost), ', '.join('%s, finished by %s: %d' % (a, b, n) for (a, b), n in sorted(by.items()))))
for r in lost[:8] + [r for r in res if 'not' in r[2] or r[1] == 3][:12]: print('   ', *r)
sys.exit(bool(lost))
