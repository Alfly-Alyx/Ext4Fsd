# check.py DIR IMAGE [final] : opens what Windows left with cryptsetup, and compares the files with FILES.txt (written by Linux),
# expected.txt (written by Windows on the volume, only at the end) and the files that it said it had flushed (serial.log)
import hashlib, os, re, subprocess, sys
D, image = sys.argv[1:3]; final = 'final' in sys.argv; name = image.split('.')[0]; bad = 0
def sh(*a, **k): return subprocess.run(a, capture_output=True, text=True, errors='replace', **k)
def say(ok, *a):
    global bad; bad += not ok; print('OK  ' if ok else 'FAIL', 'linux:', image, *a, flush=True)
sha = lambda b: hashlib.sha256(b).hexdigest(); ds = {}
def digest(p):
    with open(p, 'rb') as f: return hashlib.file_digest(f, 'sha256').hexdigest()
def content(n):
    h = sha256(n); size = 1 + int.from_bytes(h[:4], 'little') % 60000; return b''.join(sha256('%s %d' % (n, k)) for k in range((size + 31) // 32))[:size]
sha256 = lambda s: hashlib.sha256(s.encode()).digest()
info = dict((l.split()[0], l.split()[1:]) for l in open('INFO.txt')); log = open('out/serial.log', errors='replace').read()
# "ACKS image label counts" : files flushed before the cut
acks = {l: [int(x) for x in c.split(',')] for i, l, c in re.findall(r' ACKS (\S+) (\S+) ([\d,]+)', log) if i == image or final and i == name + '.final'}
def volume(dev, label):
    r = sh('e2fsck', '-y', '-E', 'journal_only', dev) if 'needs_recovery' in sh('dumpe2fs', '-h', dev).stdout else None
    if r is not None: print('     journal replayed', r.returncode)
    r = sh('e2fsck', '-fn', dev); say(r.returncode == 0, label, 'e2fsck', r.returncode)
    if r.returncode: print('\n'.join(r.stdout.splitlines()[:25]))
    m = sh('mount', '-o', 'ro', dev, 'm')
    if m.returncode: return say(False, label, 'mount', m.stderr)
    try:
        if name != 'WF':
            w = []
            for l in open('FILES.txt', encoding='utf-8').read().splitlines():
                h, q = l.split('  ', 1)
                try: g = digest('m/' + q)
                except OSError as e: g = str(e)
                if g != h: w.append(q)
            say(not w, label, 'files of Linux that differ:', len(w), *w[:3])
        if label in acks:
            n = w = 0; first = []
            for t, c in enumerate(acks[label]):
                for i in range(1, c + 1):
                    n += 1; q = '%d-%d.bin' % (t, i)
                    try: g = open('m/acked/' + q, 'rb').read()
                    except OSError as e: g = e.strerror
                    if g != content(q): w += 1; first.append(q + (' ' + g if isinstance(g, str) else ' length %d' % len(g)))
            say(n > 20 and not w, label, 'flushed files: %d, lost or wrong: %d' % (n, w), *first[:4])
        elif not final: say(False, label, 'no list of flushed files')
        if final and os.path.exists('m/expected.txt'):
            want = dict(reversed(l.split('  ', 1)) for l in open('m/expected.txt', encoding='utf-8-sig').read().splitlines()); got = {}
            for r, _, fs in os.walk('m/win'):
                for f in fs:
                    q = r + '/' + f
                    try: got[q[2:]] = 'link>' + os.readlink(q) if os.path.islink(q) else digest(q)
                    except OSError as e: got[q[2:]] = str(e)
            diff = [q for q in set(want) | set(got) if want.get(q) != got.get(q)]; say(len(want) > 20 and not diff, label, '%d files of Windows, %d differ' % (len(want), len(diff)))
            for q in sorted(diff)[:12]: print('     ', q, want.get(q, 'not in Windows'), got.get(q, 'not in Linux'))
        elif final and name[0] != 'U': say(False, label, 'no expected.txt')
        s = os.statvfs('m'); print('     %s: %d MB free of %d' % (label, s.f_bavail * s.f_frsize >> 20, s.f_blocks * s.f_frsize >> 20))
    finally: sh('umount', 'm')
loop = sh('losetup', '-fP', '--show', '%s/%s.raw' % (D, image)).stdout.strip(); p = loop + 'p1'; sh('udevadm', 'settle')
try:
    n, h = info[name]
    if h != '-':
        with open(p, 'rb') as f: say(sha(f.read(int(n))) == h, 'LUKS header not modified')
    if h == '-': volume(p, name)
    else:
        r = sh('cryptsetup', 'open', '--key-file', 'k1', p, 't'); say(r.returncode == 0, 'opened by cryptsetup', r.stderr.strip())
        if name[:2] in ('WL', 'WH'):
            vg = {'WL': 'lw-vg', 'WH': 'lh-vg'}[name]; sh('vgchange', '-ay', vg); sh('udevadm', 'settle')
            say(digest('/dev/%s/swap' % vg) == open(name + '.swap').read().strip(), 'the volume between them not modified')
            for l in ('root', 'home'): volume('/dev/%s/%s' % (vg, l), l)
        elif not r.returncode: volume('/dev/mapper/t', name)
except Exception as e: say(False, repr(e))
finally:
    if name[:2] in ('WL', 'WH'): sh('vgchange', '-an', {'WL': 'lw-vg', 'WH': 'lh-vg'}[name])
    sh('cryptsetup', 'close', 't'); sh('losetup', '-d', loop)
sys.exit(1 if bad else 0)
