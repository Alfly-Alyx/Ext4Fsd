#!/usr/bin/env python3
"""cuts.py NAME : power cuts at many moments, from the log of the writes that QEMU keeps (blklogwrites).
What was written before the last flush is on the disk. After it, any part of the writes can be missing."""
import concurrent.futures as cf, hashlib, json, os, random, re, time, struct, subprocess, sys, collections
W, NAME = '/mnt/w', sys.argv[1]; S = '/dev/shm/cuts'; os.makedirs(S, exist_ok=True); PART, SIZE = 1 << 20, 48 << 20; CUTS = 120
sys.setrecursionlimit(10000)
def data(seed, n): return bytes((i * 31 + seed * 7 + (i >> 8) * 13 + (i >> 16)) & 255 for i in range(n))
def sh(*c): return subprocess.run(c, capture_output=True, text=True, errors='replace')
def entries(f):
    with open(f, 'rb') as g:
        magic, ver, n, ss = struct.unpack('<QQQL', g.read(28)); assert magic == 0x6a736677736872, hex(magic); g.seek(ss)
        for i in range(n):
            h = g.read(ss)
            if len(h) < 32: return
            sec, ns, fl, dl = struct.unpack('<QQQQ', h[:32]); d = b'' if fl & 4 or not ns else g.read(ns * ss); yield i, sec * ss, ns * ss, fl, d
def put(img, off, d):
    a = max(off, PART); b = min(off + len(d), PART + SIZE)
    if a < b: img[a - PART:b - PART] = d[a - off:b - off]
def digest(f): h = hashlib.sha256(); h.update(open(f, 'rb').read()); return h.hexdigest()
def compare(p, want):
    m = p + '.d'; os.makedirs(m, exist_ok=True); x = sh('mount', '-o', 'loop,ro', p, m); bad = []
    if x.returncode: return ['mount ' + x.stderr]
    for n, h in want.items():
        try: g = digest(m + '/' + n)
        except OSError as e: g = str(e)
        if g != h: bad.append(n)
    for i in range(20):
        if not sh('umount', m).returncode: break
        time.sleep(.2)
    return bad
def test(p, name, want, mount):
    """returns the state of an image after a cut, all the files must have their contents"""
    r = {'name': name}; f = sh('dumpe2fs', '-h', p).stdout; r['recover'] = 'needs_recovery' in f; r['how'] = 'linux'
    if not mount: r['how'] = 'e2fsck'; sh('e2fsck', '-y', '-E', 'journal_only', p)
    elif r['recover']: m = p + '.d'; os.makedirs(m, exist_ok=True); sh('mount', '-o', 'loop', p, m); sh('umount', m)
    r['bad'] = compare(p, want)
    x = sh('e2fsck', '-fn', p); r['fsck'] = x.returncode; r['text'] = '' if x.returncode == 0 else x.stdout[-1500:]; r['shared'] = 'claimed' in x.stdout or 'Clear inode' in x.stdout or 'illegal' in x.stdout.lower() or bool(re.search(r'bitmap differences:.*\+', x.stdout))
    if x.returncode: y = sh('e2fsck', '-fy', p); r['repair'] = '%d %s' % (y.returncode, y.stdout[-1500:]); r['bad'] += ['after repair: ' + n for n in compare(p, want)]
    os.remove(p); return r
marks = json.load(open(W + '/marks.json')) if os.path.exists(W + '/marks.json') else {}
for disk in ('CUT4', 'CUTK', 'CUT3', 'CUT2', 'CUTN'):
    try:
        want_files = json.load(open('%s/%s.want' % (W, disk))); log = '%s/%s.log' % (W, disk); info = [(i, n, fl) for i, _, n, fl, _ in entries(log)]
        if not info: print('##', NAME, disk, 'no writes'); continue
        rnd = random.Random(disk); flushes = [i for i, _, fl in info if fl & 1]; points = {i for i, n, _ in info}
        want = set(rnd.sample(sorted(points), min(CUTS // 2, len(points)))) | {max(0, i + rnd.choice((-3, -2, -1, 0, 1, 2, 3))) for i in rnd.sample(flushes, min(CUTS // 2, len(flushes)))}
        want |= {m[0] + 1 for m in marks.get(disk, [])}
        base = bytearray(open('%s/%s.start' % (W, disk), 'rb').read()[PART:PART + SIZE]); pend = []; res = []; jobs = collections.deque(); k = 0
        with cf.ThreadPoolExecutor(4) as ex:
            for i, off, n, fl, d in entries(log):
                if fl & 1:
                    for o, x in pend: put(base, o, x)
                    pend = []
                if n and not fl & 4:
                    if fl & 2: put(base, off, d)
                    pend.append((off, d))
                if i in want:
                    for how in ('none', 'some', 'all'):
                        if how != 'none' and not pend: continue
                        img = bytearray(base)
                        for o, x in pend:
                            if how == 'all': put(img, o, x)
                            elif how == 'some':
                                z = rnd.random()
                                if z < .45: put(img, o, x)
                                elif z < .6: put(img, o, x[:512 * rnd.randint(0, len(x) // 512)])
                        k += 1; p = '%s/%s.%d' % (S, disk, k); open(p, 'wb').write(img)
                        while len(jobs) >= 12: res.append(jobs.popleft().result())
                        jobs.append(ex.submit(test, p, '%s entry %d %s' % (disk, i, how), want_files, k % 3 == 0))
            res += [j.result() for j in jobs]
        bad = [r for r in res if r['fsck']]; lost = [r for r in res if r['bad']]; shared = [r for r in res if r['shared']]
        print('##', NAME, disk, 'writes=%d flushes=%d cuts=%d with recovery=%d | e2fsck not clean: %d, worse than leaked blocks: %d | cuts with a wrong file: %d' % (len(info), len(flushes), len(res), sum(r['recover'] for r in res), len(bad), len(shared), len(lost)), flush=True); bad = shared + bad
        for r in bad[:3]: print('   ', r['name'], 'recover=%s how=%s' % (r['recover'], r['how'])); print(r['text'])
        for r in lost[:5]: print('   ', r['name'], r['bad'], r.get('repair'))
        json.dump(res, open('out/cuts-%s.json' % disk, 'w'))
    except Exception as e:
        import traceback; traceback.print_exc(); print('##', NAME, disk, 'FAILED', e)
