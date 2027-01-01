#!/usr/bin/env python3
"""cuts.py NAME : power cuts at many moments, from the log of the writes that QEMU keeps (blklogwrites).
What was written before the last flush is on the disk. After it, any part of the writes can be missing."""
import concurrent.futures as cf, functools, json, os, random, struct, subprocess, sys, collections
W, NAME = '/mnt/w', sys.argv[1]; S = '/dev/shm/cuts'; os.makedirs(S, exist_ok=True); PART, SIZE = 1 << 20, 48 << 20; CUTS = 250
sys.setrecursionlimit(10000)
@functools.lru_cache(200)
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
def test(p, name, files, mount):
    """returns the state of an image after a cut"""
    r = {'name': name}; f = sh('dumpe2fs', '-h', p).stdout; r['recover'] = 'needs_recovery' in f
    if mount:
        m = p + '.d'; os.makedirs(m, exist_ok=True); x = sh('mount', '-o', 'loop', p, m); r['mount'] = x.returncode; r['super'] = sh('dumpe2fs', '-h', p).stderr[-300:] if x.returncode else ''; sh('umount', m); r['how'] = 'linux'
    else: r['how'] = 'e2fsck'; sh('e2fsck', '-y', '-E', 'journal_only', p)
    x = sh('e2fsck', '-fn', p); r['fsck'] = x.returncode; r['text'] = '' if x.returncode == 0 else x.stdout[-1500:]; r['bad'] = []
    for path, seed, n in files:
        o = p + '.x'; os.path.exists(o) and os.remove(o); sh('debugfs', '-R', 'dump /%s %s' % (path, o), p); got = open(o, 'rb').read() if os.path.exists(o) else None
        if n < 0: # a file that was growing: it can be shorter, but what is in it must be right (-n is its final length)
            if got and path.startswith('short_'): # made shorter, then longer: the old data may only be there with the old size
                _, mode, _, was, cut, to = path.split('_'); was, cut, to = int(was), int(cut), int(to); r.setdefault('grown', []).append(mode); o = data(seed, was); w = bytes(to) if mode == 'size' else bytes(x | 1 for x in data(seed + 100, to))
                e = next((q for q in range(len(got)) if got[q] != (o[q] if q < was else 0) and not (q >= cut and got[q] == 0)), -1) if len(got) == was else next((q for q in range(len(got)) if got[q] != (o[q] if q < cut else w[q] if q < to else 0) and not (q >= cut and got[q] == 0)), -1)
                if e >= 0: r.setdefault('old', []).append('%s length %d, wrong from %d: %s%s' % (path, len(got), e, got[e:e + 6].hex(), ', its own old data' if got[e:e + 6] == o[e:e + 6] else ''))
            elif got:
                r.setdefault('grown', []).append(path.split('/')[-1][0]); w = data(seed, -n)
                if got != w[:len(got)] and 'nocache' not in path: # zeros are what the program reads before the data is written. Anything else is the data of somebody else
                    k = next((q for a in range(0, len(got), 512) if got[a:a + 512] != w[a:a + 512] and any(got[a:a + 512]) for q in range(a, min(a + 512, len(got))) if got[q] and got[q] != w[q:q + 1][0]), -1) if len(got) <= -n else -n
                    if k >= 0: r.setdefault('old', []).append('%s length %d, wrong from %d: %s' % (path, len(got), k, got[k:k + 6].hex()))
                    else: r['zeros'] = 1
                elif got != w[:len(got)]: k = next((q for q in range(min(len(got), -n)) if got[q] != w[q]), -n); r['bad'].append('%s length %d, wrong from %d: %s' % (path, len(got), k, got[k:k + 6].hex()))
            continue
        if got != data(seed, n): r['bad'].append(path + (' absent' if got is None else ' wrong'))
    for q in (p, p + '.x'): os.path.exists(q) and os.remove(q)
    return r
marks = json.load(open(W + '/marks.json')) if os.path.exists(W + '/marks.json') else {}
for disk in [d for d in ('SHR4', 'SHR3', 'SHR2', 'APP2', 'HOL3', 'SPL4', 'LAT4', 'LAT3', 'FUL4', 'FUL3', 'CUT4', 'CUT3', 'APP4', 'APP3', 'REF4', 'REF3') if os.path.exists('%s/%s.start' % (W, d))] if os.path.exists('blocks-only') else ('CUK4', 'CUK3') if NAME == 'tails' else ('CUT4', 'CUT3', 'CUTC', 'CUTK'):
    try:
        log = '%s/%s.log' % (W, disk); info = [(i, n, fl) for i, _, n, fl, _ in entries(log)]
        if not info: print('##', NAME, disk, 'no writes'); continue
        rnd = random.Random(disk); flushes = [i for i, _, fl in info if fl & 1]; points = {i for i, n, _ in info}
        want = set(rnd.sample(sorted(points), min(CUTS // 2, len(points)))) | {max(0, i + rnd.choice((-3, -2, -1, 0, 1, 2, 3))) for i in rnd.sample(flushes, min(CUTS // 2, len(flushes)))}
        want |= {m[0] + 1 for m in marks.get(disk, [])}
        if disk[:3] == 'CUK': want |= {m[0] + k for m in marks.get(disk, []) for k in range(0, 24, 3) if m[0] + k in points} # until the next close, and the commit
        loss = [i for i, _, fl in info if fl & 256]; want |= {i + k for i in loss for k in (0, 1, 2, 4, 8, 16, 40) if i + k in points}
        supers = [i for i, off, n, fl, _ in entries(log) if n and not fl & 4 and off <= PART + 1024 and off + n >= PART + 2048]; tear = set(rnd.sample(supers, min(40, len(supers)))); torn = []
        base = bytearray(open('%s/%s.start' % (W, disk), 'rb').read()[PART:PART + SIZE]); pend = []; res = []; jobs = collections.deque(); k = 0
        with cf.ThreadPoolExecutor(4) as ex:
            for i, off, n, fl, d in entries(log):
                if fl & 256: pend = [] # the disk lost its cache, and refuses everything for a while
                if fl & 1:
                    for o, x in pend: put(base, o, x)
                    pend = []
                if n and not fl & 4:
                    if fl & 2: put(base, off, d)
                    pend.append((off, d))
                if i in tear:
                    # the machine stops in the middle of the superblock
                    img = bytearray(base)
                    for o, x in pend[:-1]: put(img, o, x)
                    put(img, off, d[:PART + 1536 - off]); p = '%s/%s.t%d' % (S, disk, i); open(p, 'wb').write(img); torn.append(ex.submit(test, p, '%s torn super %d' % (disk, i), [], True))
                    if len(torn) >= 12: torn[-12].result()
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
                        old = [m[1:] for m in marks.get(disk, []) if m[0] < i]; files = [m for m in old if m[2] >= 0][-24 if os.path.exists('blocks-only') or disk[:3] == 'CUK' else -6:] + [m for m in old if m[2] < 0][-6:]
                        while len(jobs) >= 12: res.append(jobs.popleft().result())
                        jobs.append(ex.submit(test, p, '%s entry %d %s' % (disk, i, how), files, k % 3 == 0))
            res += [j.result() for j in jobs]
        torn = [t.result() for t in torn]; print('##', NAME, disk, 'superblock writes=%d, cut in the middle=%d: mount failed %d, not clean %d' % (len(supers), len(torn), sum(1 for r in torn if r.get('mount')), sum(1 for r in torn if r['fsck'])))
        bad = [r for r in res if r['fsck']]; lost = [r for r in res if r['bad']]; mnt = [r for r in res if r.get('mount')]
        print('##', NAME, disk, 'writes=%d flushes=%d cuts=%d needing-recovery=%d | not clean after replay: %d (e2fsck %d, linux %d of %d) | linux mount failed: %d | flushed files lost: %d' % (len(info), len(flushes), len(res),
            sum(r['recover'] for r in res), len(bad), sum(r['how'] == 'e2fsck' for r in bad), sum(r['how'] == 'linux' for r in bad), sum(r['how'] == 'linux' for r in res), len(mnt), len(lost)))
        grown = collections.Counter(g for r in res for g in r.get('grown', [])); old = [r for r in res if r.get('old')]
        if grown or loss: print('##', NAME, disk, 'cache lost %d times | images with a growing file: %s | files written through the cache with other data: %d %s, with only zeros where nothing was written yet: %d' % (len(loss), dict(grown), len(old), [r['old'][0] for r in old[:2]], sum(r.get('zeros', 0) for r in res)))
        for r in bad[:3]: print('   ', r['name'], 'recover=%s how=%s' % (r['recover'], r['how']), r.get('super')); print(r['text'])
        for r in lost[:5]: print('   ', r['name'], r['bad'])
        json.dump(res, open('out/cuts-%s.json' % disk, 'w'))
    except Exception as e:
        import traceback; traceback.print_exc(); print('##', NAME, disk, 'FAILED', e)
