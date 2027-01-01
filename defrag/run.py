#!/usr/bin/env python3
"""run.py NAME : tests one build of the driver in the VM, with real unplugs of an emulated USB key."""
import base64, hashlib, json, lzma, os, queue, re, shutil, socket, struct, subprocess, sys, threading, time
W, OUT, NAME = '/mnt/w', 'out', sys.argv[1]
T0 = time.time(); results = []; resets = 0

def say(*a):
    l = '%7.1f ' % (time.time() - T0) + ' '.join(str(x) for x in a); print(l, flush=True); open(OUT + '/log.txt', 'a').write(l + '\n')
def data(seed, n): return __import__('random').Random(seed).randbytes(n)
def sh(*c): return subprocess.run(c, capture_output=True, text=True, errors='replace')
class Hang(Exception): pass

# ---- disks : the partition starts at 1 MiB, its size is in SIZE
SIZE = {}; WANT = {}
def ok(*c):
    r = sh(*c); assert r.returncode == 0, (c, r.stdout, r.stderr); return r.stdout
class Mounted:
    def __init__(s, p, opt='ro'): s.p, s.o, s.m = p, opt, p + '.mnt'
    def __enter__(s): os.makedirs(s.m, exist_ok=True); ok('mount', '-o', 'loop,' + s.o, s.p, s.m); return s.m
    def __exit__(s, *a): ok('umount', s.m)
def digest(f):
    h = hashlib.sha256()
    with open(f, 'rb') as g:
        for d in iter(lambda: g.read(1 << 20), b''): h.update(d)
    return h.hexdigest()
FVE = 'System Volume Information/FVE2.{e40ad34d-dae9-4bc7-95bd-b16218c10f72}.1'; PLACE = {}
def place(m): return re.findall(r'^\s*\d+:.*?(\d+\.\.\s*\d+):\s*(\d+\.\.\s*\d+):', sh('filefrag', '-v', m + '/' + FVE).stdout, re.M)
def frags(m):
    """number of fragments of the large files, a hole or the block of block numbers of ext2/3 is not counted"""
    r = {}
    for d in ('big', 'deep'):
        for n in sorted(os.listdir(m + '/' + d)):
            last = None; c = 0
            for l in sh('filefrag', '-v', m + '/%s/%s' % (d, n)).stdout.splitlines():
                x = re.match(r'\s*\d+:\s*(\d+)\.\.\s*(\d+):\s*(\d+)\.\.\s*(\d+):', l)
                if x: c += last is None or not 0 <= int(x[3]) - last - 1 <= 3; last = int(x[4])
            r[d + '/' + n] = c
    return r
def make(serial, mb, kind, bs, feat, sig):
    """A volume with many small files and holes between them, then files that were written into the holes."""
    p = W + '/fs'; mb <<= 20; SIZE[serial] = mb; open(p, 'wb').truncate(0); open(p, 'r+b').truncate(mb)
    ok('mke2fs', '-q', '-F', '-m', '0', '-t', kind, '-b', str(bs), *(['-O', feat] if feat else []), p); rnd = __import__('random').Random(serial); want = {}
    with Mounted(p, 'rw') as m:
        for d in ('small', 'big', 'deep', 'other'): os.mkdir(m + '/' + d)
        i = 0; free = lambda: (lambda v: v.f_bavail * v.f_frsize)(os.statvfs(m)); 
        while free() > mb * .20: open(m + '/small/s%d' % i, 'wb').write(data(i, bs * rnd.randint(2, 24))); i += 1
        os.sync(); left = free() - mb // 80
        with open(m + '/pad', 'wb') as f:
            while left > 0: f.write(bytes(min(left, 1 << 20))); left -= 1 << 20
        for j in range(0, i, 2): os.remove(m + '/small/s%d' % j)
        os.sync()
        def put(n, size, seed):
            with open(m + '/' + n, 'wb') as f: f.write(data(seed, size)); f.flush(); os.fsync(f.fileno())
        for j in range(8 if mb <= 48 << 20 else 12): put('big/b%d.bin' % j, mb // 130 + rnd.randint(0, 99999), 1000 + j)
        put('deep/d.bin', mb // 24 + 77, 2000)
        with open(m + '/deep/sparse.bin', 'wb') as f:
            for j in range(40): f.seek(j * 5 * 65536); f.write(data(3000 + j, 65536 + 333)); f.flush(); os.fsync(f.fileno())
        if kind == 'ext4':
            ok('fallocate', '-l', str(mb // 64), m + '/deep/unwritten.bin')
            with open(m + '/deep/unwritten.bin', 'r+b') as f:
                for j in range(6): f.seek(j * 200000 + 5000); f.write(data(4000 + j, 30000))
        put('big/linked.bin', mb // 100, 2001); os.link(m + '/big/linked.bin', m + '/other/linked2.bin'); put('big/churn.bin', mb // 50, 2002)
        put('big/immutable.bin', mb // 100, 2003); ok('chattr', '+i', m + '/big/immutable.bin'); os.mkdir(m + '/boot'); put('boot/kernel', mb // 100, 2004); os.mkdir(m + '/System Volume Information'); put(FVE, 200000, 2005); PLACE[serial] = place(m)
        os.remove(m + '/pad'); os.sync()
        for r, _, fs in os.walk(m):
            for f in fs: q = os.path.join(r, f); want[os.path.relpath(q, m)] = digest(q)
        fr = frags(m); say(serial, 'fragments', fr)
    WANT[serial] = want; json.dump(want, open('%s/%s.want' % (W, serial), 'w')); r = sh('e2fsck', '-fn', p); assert r.returncode == 0, r.stdout
    f = '%s/%s.raw' % (W, serial); n = mb // 512; b = bytearray(1 << 20); b[440:444] = struct.pack('<I', 0x5E570000 + sig); b[446:462] = struct.pack('<B3sB3sII', 0, b'\xfe\xff\xff', 0x07, b'\xfe\xff\xff', 2048, n); b[510:512] = b'\x55\xaa'
    with open(f, 'wb') as g: g.write(b); g.write(open(p, 'rb').read()); g.write(bytes(1 << 20))
    os.remove(p)
def part(f, o, size):
    with open(f, 'rb') as a, open(o, 'wb') as b: a.seek(1 << 20); shutil.copyfileobj(a, b, 1 << 20); b.truncate(size)
def compare(m, want, skip=()):
    bad = []
    for n, h in want.items():
        if n in skip: continue
        try: x = digest(m + '/' + n)
        except OSError as e: x = str(e)
        if x != h: bad.append(n)
        if x != h and '/tail' in n:
            b = open(m + '/' + n, 'rb').read(); z = [i for i, c in enumerate(b) if c not in (0, 0xaa)]; k = b.count(0xaa); say('  ', n, 'size', len(b), 'aa', k, 'other', len(z), z[:1], z[-1:])
    return bad
def photo(serial, tag, skip=(), leaks=False):
    """What is on the disk now: e2fsck after the replay of the journal, contents of all files, fragments"""
    p = '%s/%s.%s.img' % (W, serial, tag); part('%s/%s.raw' % (W, serial), p, SIZE[serial]); 
    with open(p, 'rb') as g: g.seek(1024 + 0x3A); state = struct.unpack('<H', g.read(2))[0]
    if state & 2: rec('DAMAGE FLAG %s %s' % (serial, tag), state)
    j = 'needs_recovery' in sh('dumpe2fs', '-h', p).stdout
    if j: sh('e2fsck', '-y', '-E', 'journal_only', p)
    r = sh('e2fsck', '-fn', p); t = r.stdout
    if r.returncode: open('%s/%s.%s.fsck' % (OUT, serial, tag), 'w').write(t); say(t[-1500:])
    if r.returncode and leaks: r2 = sh('e2fsck', '-fy', p); say('repair', r2.returncode)
    with Mounted(p) as m: bad = compare(m, WANT[serial], skip); 'big/churn.bin' in bad and serial in KB and rec('wrong file ' + serial, explain(m, serial)); fr = frags(m); say('BitLocker file', len(PLACE[serial]), 'parts,', 'SAME PLACE' if place(m) == PLACE[serial] else 'MOVED %s %s' % (PLACE[serial], place(m)))
    os.remove(p); rec('photo %s %s' % (serial, tag), 'e2fsck=%d%s files=%d different=%d %s | fragments %s' % (r.returncode, ' (journal replayed)' if j else '', len(WANT[serial]), len(bad), bad[:5], ' '.join('%s=%d' % (k.split('/')[1].split('.')[0], v) for k, v in fr.items())))
    return r.returncode, bad, fr
def rec(what, value): say('##', what, ':', value); results.append((what, value))

# ---- virtual machine
def mon(cmd):
    s = socket.socket(socket.AF_UNIX); s.settimeout(10); s.connect(W + '/mon'); o = b''
    try:
        def answer():
            o = b''
            while not o.endswith(b'(qemu) '):
                d = s.recv(4096)
                if not d: break     # closed by "quit"
                o += d
            return o
        answer(); s.sendall(cmd.encode() + b'\n'); o = answer()
    except OSError: pass
    s.close(); t = o.decode(errors='replace').split('\n', 1)[-1].replace('(qemu) ', '').strip()
    if t and not cmd.startswith('info'): say('monitor', cmd, '->', t)
    return t
def screen(tag): mon('screendump %s/s.ppm' % W); time.sleep(1); sh('convert', W + '/s.ppm', '-resize', '60%', '%s/screen-%s.png' % (OUT, tag))
replies = {}; hello = queue.Queue(); cv = threading.Condition(); ser = None; num = 0
def reader():
    b = b''
    while True:
        try: d = ser.recv(4096)
        except OSError: return
        if not d: return
        b += d
        while b'\n' in b:
            l, b = b.split(b'\n', 1); l = l.decode(errors='replace').strip(); i = l.find('HELLO')
            if i >= 0: say(l[i:]); hello.put(l)
            m = re.search(r'R\|(\d+)\|(.*)', l)
            if m:
                with cv: replies[int(m[1])] = m[2]; cv.notify_all()
def start(*c):
    global num; num += 1; ser.sendall(('%d|' % num + '|'.join(str(x) for x in c) + '\n').encode()); return num
def wait(n, sec, what):
    with cv:
        if not cv.wait_for(lambda: n in replies, sec): raise Hang('%s: no answer after %d s' % (what, sec))
        return replies.pop(n)
def do(*c, t=60, quiet=False):
    what = ' '.join(str(x) for x in c)[:80]; t1 = time.time(); r = wait(start(*c), t, what)
    if not quiet: say(what, '->', r, '(%.1f s)' % (time.time() - t1))
    return r
def ps(script, t=90): return do('ps', base64.b64encode(("$ProgressPreference='SilentlyContinue';" + script).encode('utf-16le')).decode(), t=t, quiet=True)
def recover(tag):
    """After a hang: keep the screen, force a memory dump, then start Windows again."""
    global resets; resets += 1; screen(tag + '-hang'); mon('nmi'); last = None; same = 0
    for i in range(40):
        time.sleep(10); mon('screendump %s/s.ppm' % W); time.sleep(1); h = hashlib.md5(open(W + '/s.ppm', 'rb').read()).hexdigest(); same = same + 1 if h == last else 0; last = h
        if same >= 5: break
    screen(tag + '-after-nmi'); 
    while not hello.empty(): hello.get()
    for k in list(plugged): mon('device_del ' + k); plugged.discard(k)
    if resets > 5: raise SystemExit('too many hangs')
    mon('system_reset'); hello.get(timeout=900); time.sleep(5)
plugged = set(); nplug = 0
def plug(serial, letter):
    global nplug; nplug += 1; k = 'u%d' % nplug
    mon('drive_add 0 if=none,id=d%s,format=raw,file=%s/%s.raw,cache=writeback' % (k, W, serial)); mon('device_add usb-storage,bus=xhci.0,id=%s,drive=d%s,serial=%s,removable=on' % (k, k, serial)); plugged.add(k)
    attach(serial, letter); return k
def pull(k): mon('device_del ' + k); plugged.discard(k); say('PULLED', k)
def attach(serial, letter):
    o = ps("""$ErrorActionPreference='SilentlyContinue'; foreach($i in 1..30){ $d = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq '%s' }; if ($d) { break }; Start-Sleep 1 }
if (!$d) { 'no disk: ' + ((Get-Disk | %% { "$($_.Number)/$($_.SerialNumber)/$($_.BusType)" }) -join ' '); exit }
if ($d.IsOffline) { Set-Disk $d.Number -IsOffline $false }; if ($d.IsReadOnly) { Set-Disk $d.Number -IsReadOnly $false }; Start-Sleep 1
"select disk $($d.Number)", 'select partition 1', 'remove all noerr', 'assign letter=%s' | Set-Content C:\\t\\dp-%s.txt; $o = diskpart /s C:\\t\\dp-%s.txt | Select -Last 2
"disk=$($d.Number) bus=$($d.BusType) $($o -join ' ')" """ % (serial, letter, letter, letter), 120)
    say('attach', serial, o); m = re.search(r'disk=(\d+)', o)
    if not m: raise Exception('attach %s: %s' % (serial, o))
    f = do('format', letter, t=60)
    if not f.upper().startswith('EXT'): raise Exception('attach %s: file system %s' % (serial, f))
    return m[1]
def scenario(name, f, *a):
    say('=====', name)
    try: f(*a); rec(name, 'finished')
    except Hang as e: rec(name, 'HANG ' + str(e)); recover(re.sub(r'\W+', '-', name))
    except Exception as e: rec(name, 'STOPPED %s: %s' % (type(e).__name__, e))
def wait_gone(letter):
    t = time.time()
    while do('exists', letter, t=60, quiet=True) == 'yes':
        if time.time() - t > 60: raise Exception('letter still there 60 s after the unplug')
        time.sleep(1)

# ---- scenarios
EXE = 'C:\\t\\Ext2Defrag.exe'
def out(cmd, t=300):
    r = ps("$o = cmd /c '%s 2>&1'; $c = $LASTEXITCODE; ($o -join ' // ') + ' [exit ' + $c + ']'" % cmd, t); say(cmd, '->', r); return r
def verify(serial, l, skip=()):
    """all the files as Windows reads them, without its cache"""
    w = {k: v for k, v in WANT[serial].items() if k not in skip}; bad = 0; names = sorted(w); miss = []
    r = do('hashes', l + ':\\', t=300, quiet=True); got = dict(x.rsplit('=', 1) for x in r.split('*') if '=' in x)
    miss = [n for n in names if got.get(n.replace('/', '\\')) != w[n][:16]]; rec('read by Windows ' + serial, 'files=%d different=%d %s' % (len(names), len(miss), miss[:4]))
def hdd(serial, l):
    attach(serial, l); out('defrag.exe %s: /A /V' % l); out('defrag.exe %s: /U /V' % l); out('defrag.exe %s: /O' % l); say('events', ps("Get-WinEvent -FilterHashtable @{LogName='Application';ProviderName='Microsoft-Windows-Defrag'} -MaxEvents 6 | % { $_.Message } | Out-String", 60)); rec('Optimize-Volume ' + serial, ps("try { Optimize-Volume -DriveLetter %s -Analyze -Verbose -ErrorAction Stop 4>&1 | Out-String } catch { 'ERR ' + $_ }" % l, 200))
    out(EXE + ' %s: /A' % l); n = start('hashes', l + ':\\'); rec('Ext2Defrag ' + serial, out(EXE + ' %s: /V' % l)); wait(n, 200, 'reading during the defragmentation'); verify(serial, l); rec('again ' + serial, out(EXE + ' %s:' % l)); do('flush', l); photo(serial, '1-defragmented')
    rec('shuffle ' + serial, do('shuffle', l, l + ':\\', 25, 3, 0, t=200)); verify(serial, l); rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, '2-shuffled')
    rec('Ext2Defrag ' + serial, out(EXE + ' %s:' % l)); rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, '3-defragmented')
def damage(serial, l): rec('damage reported by the driver ' + serial, ps("(fsutil dirty query %s:) + ' // events: ' + @(Get-WinEvent -FilterHashtable @{LogName='System'; Id=55,98,130,131,140} -ErrorAction SilentlyContinue | ? { $_.Message -match 'corrupt|chkdsk' -or $_.ProviderName -match 'Ext2|Ntfs' }).Count" % l))
def busy(serial, l):
    """The same file is moved, written, read, made longer and shorter, while others are created and deleted."""
    attach(serial, l); rec('tail ' + serial, do('tail', l + ':\\other')); rec('churn alone ' + serial, do('churn', l + ':\\big\\churn.bin', 240 if serial in ('BSY2', 'BSY3') else 45, 1, t=400)); d = 200 if serial == 'BSYN' else 40
    if serial == 'BSYN': n = [start('churn', l + ':\\big\\churn.bin', d, 3), start('load', l + ':', d, 4, 1)]; rec('churn with load ' + serial, wait(n[0], 400, 'churn')); rec('load alone ' + serial, wait(n[1], 400, 'load'))
    n = [start('churn', l + ':\\big\\churn.bin', d, 5), start('load', l + ':', d, 4, 1), start('shuffle', l, l + ':\\', d, 3, 1)]; time.sleep(8)
    for i in range(3): out(EXE + ' %s:' % l)
    r = wait(n[0], 400, 'churn'); rec('churn ' + serial, r); rec('load ' + serial, wait(n[1], 400, 'load')); rec('shuffle ' + serial, wait(n[2], 400, 'shuffle')); m = re.search(r'sha=(\w+)', r)
    if m: WANT[serial]['big/churn.bin'] = m[1]
    import hashlib, itertools; no = 0
    for o, cut, grow, _ in itertools.product((0, 1, 2, 3, 4), (5000, 70001, 4096), (5900, 71000, 200000), (0, 1)):
        if grow > cut: WANT[serial]['other/tail%d.bin' % no] = hashlib.sha256(b'\xaa' * cut + (b'\0' * (max(cut, grow - 5000) - cut) if o == 4 else b'\0' * (grow - cut) if o < 3 else b'\0' * (grow - cut - 10) + b'\x55' + b'\0' * 9)).hexdigest(); no += 1
    # files that disappear while they are moved must not make the driver report a damaged volume
    n = [start('vanish', l, 90, 9), start('load', l + ':', 90, 2, 0)]; out(EXE + ' %s:' % l); x = wait(n[0], 400, 'vanish'); rec('vanish ' + serial, x); WANT[serial].update(('other/kept%s.bin' % a, b) for a, b in re.findall(r'kept(\d+)=(\w+)', x)); rec('load ' + serial, wait(n[1], 400, 'load')); verify(serial, l); damage(serial, l)
    rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'after')
def freed(serial, l):
    """A file is shortened, another one gets its blocks, then the first one is deleted: nothing may be freed twice."""
    attach(serial, l); r = ps(r"""if (!('Agent' -as [type])) { Add-Type -Path C:\t\agent.cs -ReferencedAssemblies System.dll, System.Core.dll }; $d = '%s:\other'; $f = [IO.File]::Open("$d\a.bin", 'Create', 'ReadWrite', 'ReadWrite,Delete'); $x = [Agent]::Data(1, 6000000); $f.Write($x, 0, $x.Length); $f.Flush($true); $f.SetLength(20000); $f.Flush($true)
[void][Agent]::Flush('%s'); Start-Sleep 12; $n = [int](New-Object IO.DriveInfo '%s').AvailableFreeSpace; $n -= 400KB; $x = [Agent]::Data(2, $n); $b = [IO.File]::Create("$d\b.bin"); $b.Write($x, 0, $n); $b.Flush($true); $b.Close(); [void][Agent]::Flush('%s')
$f.Close(); [IO.File]::Delete("$d\a.bin"); [void][Agent]::Flush('%s'); Start-Sleep 12; $i = 0; foreach ($i in 1..40) { try { [IO.File]::WriteAllBytes("$d\c$i.bin", [Agent]::Data(50 + $i, 10000)) } catch { "c$i : $_"; break } }
$h = [Security.Cryptography.SHA256]::Create(); 'size ' + $n + ' sha=' + [BitConverter]::ToString($h.ComputeHash($x)).Replace('-', '').ToLower()""" % (l, l, l, l, l), 250); rec('freed twice ' + serial, r)
    m = re.search(r'sha=(\w+)', r)
    if m: WANT[serial]['other/b.bin'] = m[1]
    verify(serial, l); damage(serial, l); rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'after')
def grow(serial, l):
    """Files are made shorter, then longer, while Windows writes them: no old data may appear."""
    attach(serial, l); sec = 2700 if NAME == 'long' else 180; rec('grow ' + serial, do('grow', l, sec, t=sec + 300)); verify(serial, l); damage(serial, l); rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'after')
KB = {}
def kb_of(q):
    r = []
    for i in range(0, len(q), 1024):
        h = 1; b = q[i:i + 1024]
        for c in b: h = (h * 31 + c) % 65521
        r.append('%04x' % ((h or 1) if any(b) else 0))
    return r
def explain(m, serial):
    """Which blocks of the file are wrong on the disk, and what is there?"""
    f = m + '/big/churn.bin'; q = open(f, 'rb').read(); size, want = KB[serial]; got = kb_of(q); bad = [i for i in range(max(len(got), len(want))) if i >= len(got) or i >= len(want) or got[i] != want[i]]
    say('WRONG FILE size on the disk', len(q), 'for Windows', size, 'wrong KB', len(bad)); runs = []
    for i in bad:
        if runs and runs[-1][1] == i - 1: runs[-1][1] = i
        else: runs.append([i, i])
    for a, b in runs[:25]: say('  KB %d-%d' % (a, b), 'zero for Windows', sum(x == '0000' for x in want[a:b + 1]), 'zero on the disk', sum(x == '0000' for x in got[a:b + 1]), 'start', q[a * 1024:a * 1024 + 48].hex(), 'end', q[b * 1024 + 976:b * 1024 + 1024].hex(), 'data until byte', len(q[b * 1024:b * 1024 + 1024].rstrip(b'\0')))
    say(sh('filefrag', '-v', f).stdout[:3500]); return 'size %d/%d, %d KB wrong: %s' % (len(q), size, len(bad), runs[:12])
def again(serial, l):
    """One file is moved, written, made longer and shorter, then the volume is dismounted, many times: is the file on the disk the one Windows has read?"""
    end = time.time() + 4200; n = found = 0
    while time.time() < end and found < 4:
        n += 1; attach(serial, l); ps("Remove-Item %s:\\other\\kept*.bin, %s:\\other\\gone*.bin -Force -ErrorAction SilentlyContinue" % (l, l)); [WANT[serial].pop(k) for k in list(WANT[serial]) if '/kept' in k]
        w = [start('churn', l + ':\\big\\churn.bin', 50, 100 * int(sys.argv[1][-1]) + n), start('load', l + ':', 50, 4, 1), start('shuffle', l, l + ':\\', 50, 3, 1)]; time.sleep(5)
        for i in range(2): out(EXE + ' %s:' % l)
        r = wait(w[0], 400, 'churn'); wait(w[1], 400, 'load'); wait(w[2], 400, 'shuffle'); m = re.search(r'wrong=(\d+).*sha=(\w+)', r)
        if not m or m[1] != '0': rec('churn %s %d' % (serial, n), r); found += 1
        if m: WANT[serial]['big/churn.bin'] = m[2]
        if n % 2: w = [start('vanish', l, 20, n), start('load', l + ':', 20, 2, 0)]; out(EXE + ' %s:' % l); x = wait(w[0], 400, 'vanish'); wait(w[1], 400, 'load'); WANT[serial].update(('other/kept%s.bin' % a, b) for a, b in re.findall(r'kept(\d+)=(\w+)', x)); 'wrong=0' in x or rec('vanish %s %d' % (serial, n), x)
        z, k = do('kb', l + ':\\big\\churn.bin', quiet=True).split(':'); KB[serial] = int(z), re.findall('....', k); verify(serial, l); do('dismount', l, t=120); c, bad, _ = photo(serial, 'round%d' % n); found += bool(c or bad)
    rec('ROUNDS ' + serial, 'rounds=%d with an error=%d' % (n, found)); damage(serial, l)
def diag(serial, l):
    attach(serial, l); do('tail', l + ':\\other'); do('churn', l + ':\\big\\churn.bin', 45, 1, t=400)
    for k in range(2):
        n = [start('churn', l + ':\\big\\churn.bin', 40, 5), start('load', l + ':', 40, 4, 1), start('shuffle', l, l + ':\\', 40, 3, 1)]; time.sleep(8)
        for i in range(3): out(EXE + ' %s:' % l)
        r = wait(n[0], 400, 'churn'); rec('churn %s %d' % (serial, k), r); rec('load ' + serial, wait(n[1], 400, 'load')); rec('shuffle ' + serial, wait(n[2], 400, 'shuffle'))
    rec('dismount ' + serial, do('dismount', l, t=120))
def auto(serial, l):
    """the weekly task: it must be registered, run as the system, and choose by itself"""
    # as in INSTALL.md: the program is in Program Files, a path with a space
    PF = 'C:\\Program Files\\Ext2Fsd\\Ext2Defrag.exe'; X = '"%s"' % PF; ps("New-Item -ItemType Directory -Force 'C:\\Program Files\\Ext2Fsd' | Out-Null; Copy-Item %s 'C:\\Program Files\\Ext2Fsd'" % EXE)
    n = attach(serial, l); q = "(schtasks /query /tn Ext2Fsd\\Optimize /xml) -join ' '"; go = "schtasks /run /tn Ext2Fsd\\Optimize; Start-Sleep 3; foreach ($i in 1..60) { if ((Get-ScheduledTask Optimize).State -ne 'Running') { break }; Start-Sleep 1 }; 'result ' + (Get-ScheduledTask Optimize | Get-ScheduledTaskInfo).LastTaskResult"
    rec('install', out(X + ' /INSTALL')); say(ps(q)); rec('exclude', out(X + ' %s: /EXCLUDE' % l)); rec('auto, excluded', out(X + ' /AUTO')); rec('include', out(X + ' %s: /INCLUDE' % l))
    rec('windows task disabled', ps("Get-ScheduledTask ScheduledDefrag | %% State; Disable-ScheduledTask ScheduledDefrag \\Microsoft\\Windows\\Defrag\\ | Out-Null; & '%s' /AUTO" % PF)); rec('windows task enabled', ps("Enable-ScheduledTask ScheduledDefrag \\Microsoft\\Windows\\Defrag\\ | %% State; (Get-ScheduledTask ScheduledDefrag).Settings.MaintenanceSettings | Out-String"%()))
    lock = "$m = New-Object Threading.Mutex($true, 'Global\\VolFormatOptimize-Disk%s'); & '%s' %s; \"exit $LASTEXITCODE\""; rec('already in use, by hand', ps(lock % (n, PF, l + ': /D'))); rec('already in use, automatic', ps(lock % (n, PF, '/AUTO')))
    rec('task run', ps(go, 200)); rec('after the task', out(X + ' %s: /A' % l)); rec('auto again', out(X + ' /AUTO')); rec('settings', ps("reg query HKLM\\SOFTWARE\\Ext2Fsd /s")); verify(serial, l); do('flush', l); photo(serial, 'after the task')
    ck = "reg query HKLM\\SOFTWARE\\VolFormat /s 2>&1"; rec('registered', ps(ck)); ps("Copy-Item C:\\t\\volformat.com C:\\Windows\\System32\\defrag.com")
    for x in ('%s: /A', '%s:', '%s: /D', '%s: /L', 'C: /A'): x = x % l if '%' in x else x; rec('defrag ' + x, ps('cmd /c "defrag %s & call echo exit %%^errorlevel%%"' % x, 200))
    ps("Remove-Item C:\\Windows\\System32\\defrag.com")
    # another system has mounted the volume while Windows was hibernated
    with open('%s/%s.raw' % (W, serial), 'r+b') as g: g.seek((1 << 20) + 1024 + 0x34); c = struct.unpack('<H', g.read(2))[0]; g.seek((1 << 20) + 1024 + 0x34); g.write(struct.pack('<H', c + 1)); g.flush(); os.fsync(g.fileno())
    rec('changed by another system', out(X + ' %s: /D' % l)); ps("reg add HKLM\\SOFTWARE\\VolFormat\\Checkers\\ext2/ext3/ext4 /v Library /d x.dll /f"); rec('uninstall', out(X + ' /UNINSTALL')); rec('left with Library', ps(ck)); out(X + ' /INSTALL'); ps("reg delete HKLM\\SOFTWARE\\VolFormat\\Checkers\\ext2/ext3/ext4 /v Library /f"); out(X + ' /UNINSTALL'); rec('left without', ps(ck)); rec('task left', ps(q))
def task(serial, l):
    """the weekly task again and again: when does it return an error ?"""
    attach(serial, l); codes = {}; ps("Set-Content C:\\t\\t.cmd \"%s /AUTO /V > C:\\t\\t.txt 2>&1`r`nexit /b %%errorlevel%%\"; schtasks /create /tn again /sc once /st 23:59 /ru SYSTEM /rl HIGHEST /f /tr C:\\t\\t.cmd" % EXE)
    for i in range(45):
        do('shuffle', l, l + ':\\', 2, 3, 0, t=200, quiet=True)
        if i % 3 == 1: n = start('load', l + ':', 6, 2, 1)
        o = ps("schtasks /run /tn again | Out-Null; Start-Sleep 1; foreach ($i in 1..90) { if ((Get-ScheduledTask again).State -ne 'Running') { break }; Start-Sleep 1 }; 'result ' + (Get-ScheduledTask again | Get-ScheduledTaskInfo).LastTaskResult + ' // ' + ((Get-Content C:\\t\\t.txt | ? { $_ -notmatch 'fragments: |fragments\\)$|be moved: ' }) -join ' // ')", 200)
        if i % 3 == 1: wait(n, 100, 'load')
        c = o.split(' // ')[0]; codes[c] = codes.get(c, 0) + 1; say(i, o[:3000] if c != 'result 0' or i < 2 else c)
    rec('results of the task ' + serial, codes); verify(serial, l); rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'after')
def ssd(serial, l):
    attach(serial, l); used = lambda: os.stat('%s/%s.raw' % (W, serial)).st_blocks // 2048; u = used(); [out('defrag.exe %s: %s /V' % (l, o)) for o in ('/A', '/O', '/L')]; rec('Optimize-Volume ReTrim', ps("try { Optimize-Volume -DriveLetter %s -ReTrim -Verbose -ErrorAction Stop 4>&1 | Out-String } catch { 'ERR ' + $_ }" % l, 200)); rec('MB on the host before the trim', '%d then %d' % (u, used())); rec('SSD ' + serial, out(EXE + ' %s:' % l)); do('flush', l); rec('MB on the host after', used()); verify(serial, l); photo(serial, 'trimmed'); rec('SSD /L ' + serial, out(EXE + ' %s: /L' % l)); rec('SSD /F ' + serial, out(EXE + ' %s: /D /V' % l)); verify(serial, l); photo(serial, 'after')
def usb(serial, l, sec):
    k = plug(serial, l); rec('USB ' + serial, out(EXE + ' %s:' % l)); n = start('shuffle', l, l + ':\\', 30, 3, 0); time.sleep(sec); pull(k); photo(serial, 'pulled', leaks=True); rec('shuffle ' + serial, wait(n, 150, 'move during the unplug')); wait_gone(l); time.sleep(3)
    k = plug(serial, l); rec('USB again ' + serial, out(EXE + ' %s: /D' % l)); rec('dismount ' + serial, do('dismount', l, t=90)); photo(serial, 'after', leaks=True); pull(k); wait_gone(l)
def unplug(serial, l):
    for i in range(12):
        k = plug(serial, l); n = start('shuffle', l, l + ':\\', 12, 3, 0); time.sleep(3 + i % 4); pull(k); t = time.time(); r = wait(n, 130, 'move during the unplug %d' % i); rec('unplug %s %d' % (serial, i), '%.0f s %s' % (time.time() - t, r)); wait_gone(l); time.sleep(2)
def cut(serial, l):
    """cuts.py examines the log of the disk writes later"""
    attach(serial, l); rec('Ext2Defrag ' + serial, out(EXE + ' %s:' % l)); rec('shuffle ' + serial, do('shuffle', l, l + ':\\', 12, 2, 0, t=200)); rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'dismounted')

sata = [('HD4K', 256, 'ext4', 4096, 'metadata_csum,64bit'), ('HD41', 200, 'ext4', 1024, 'metadata_csum'), ('HD3K', 256, 'ext3', 4096, ''), ('HD2X', 128, 'ext2', 1024, ''), ('HD4N', 200, 'ext4', 4096, '^has_journal'), ('SSD4', 128, 'ext4', 4096, ''), ('AUTO', 128, 'ext4', 4096, 'metadata_csum')]
more = [('BSY4', 256, 'ext4', 4096, 'metadata_csum'), ('BSY1', 200, 'ext4', 1024, ''), ('BSY3', 256, 'ext3', 1024, ''), ('BSY2', 200, 'ext2', 4096, ''), ('BSYN', 200, 'ext4', 1024, '^has_journal')]
keys = [('USB4', 128, 'ext4', 4096, 'metadata_csum'), ('USB3', 128, 'ext3', 1024, ''), ('USB2', 128, 'ext2', 4096, '')]
cuts = [('CUT4', 48, 'ext4', 4096, 'metadata_csum,64bit'), ('CUTK', 48, 'ext4', 1024, 'metadata_csum'), ('CUT3', 48, 'ext3', 1024, ''), ('CUT2', 48, 'ext2', 1024, ''), ('CUTN', 48, 'ext4', 4096, '^has_journal')]
freeds = [('FR31', 48, 'ext3', 1024, ''), ('FR21', 48, 'ext2', 1024, ''), ('FR24', 128, 'ext2', 4096, ''), ('FR41', 48, 'ext4', 1024, '')]
diags = [('DG%s' % c, 256, 'ext4', 4096, 'metadata_csum') for c in 'ABCDEF']
NAME = re.sub(r'\d+$', '', NAME); GROUPS = {'long': ([('GR24', 128, 'ext2', 4096, '')], []), 'again': ([('BSY1', 200, 'ext4', 1024, '') if sys.argv[1] == 'again5' else ('BSYN', 200, 'ext4', 1024, '^has_journal')], []), 'grow': ([('GR24', 128, 'ext2', 4096, ''), ('GR31', 128, 'ext3', 1024, ''), ('GR44', 128, 'ext4', 4096, 'metadata_csum')], []), 'freed': (freeds, []), 'diag': (diags, []), 'hdd': (sata, []), 'busy': (more, []), 'cut': (keys, cuts), 'usbs': (keys, []), 'task': ([('TSK4', 128, 'ext4', 4096, 'metadata_csum'), ('TSK3', 128, 'ext3', 1024, '')], []), 'unplug': ([('USB2', 128, 'ext2', 4096, ''), ('USB4', 128, 'ext4', 4096, 'metadata_csum')], [])}; sata, cuts = GROUPS[NAME]
for i, x in enumerate(sata + cuts): make(*x, i + 1)
for x in cuts: shutil.copy('%s/%s.raw' % (W, x[0]), '%s/%s.start' % (W, x[0]))
c = ['qemu-system-x86_64', '-enable-kvm', '-machine', 'pc', '-cpu', 'host,pmu=off', '-smp', '4', '-m', '6G', '-drive', 'if=ide,index=0,format=raw,file=%s/win.raw,cache=unsafe' % W, '-device', 'ich9-ahci,id=ahci', '-device', 'qemu-xhci,id=xhci',
     '-nic', 'none', '-vga', 'std', '-display', 'none', '-chardev', 'socket,id=ser,path=%s/ser,server=on,wait=off,logfile=%s/serial.log' % (W, OUT), '-serial', 'chardev:ser', '-monitor', 'unix:%s/mon,server,nowait' % W, '-rtc', 'base=localtime']
if os.path.exists(W + '/v.fd'): c += ['-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd', '-drive', 'if=pflash,format=raw,file=%s/v.fd' % W]
c += ['-device', 'ich9-ahci,id=ahci2']
for i, x in enumerate(sata if NAME not in ('cut', 'unplug', 'usbs') else []): s = x[0]; c += ['-drive', 'if=none,id=s%d,format=raw,file=%s/%s.raw,cache=writeback,discard=unmap' % (i, W, s), '-device', 'ide-hd,bus=ahci%s.%d,drive=s%d,serial=%s,rotation_rate=%d' % ('2' if i > 5 else '', i % 6, i, s, 1 if s == 'SSD4' else 7200)]
for i, (s, *_) in enumerate(cuts): c += ['-blockdev', 'driver=file,node-name=f%d,filename=%s/%s.raw' % (i, W, s), '-blockdev', 'driver=raw,node-name=r%d,file=f%d' % (i, i), '-blockdev', 'driver=file,node-name=l%d,filename=%s/%s.log' % (i, W, s),
      '-blockdev', 'driver=blklogwrites,node-name=w%d,file=r%d,log=l%d,log-sector-size=512' % (i, i, i), '-device', 'ide-hd,bus=ahci2.%d,drive=w%d,serial=%s,rotation_rate=7200' % (i, i, s)]
for s, *_ in cuts: open('%s/%s.log' % (W, s), 'wb').close()
q = subprocess.Popen(c); time.sleep(3); assert q.poll() is None
ser = socket.socket(socket.AF_UNIX); ser.connect(W + '/ser'); threading.Thread(target=reader, daemon=True).start()
code = 0
try:
    for i in range(80):
        try: hello.get(timeout=30); break
        except queue.Empty: i % 4 or screen('boot-%02d' % i)
    else: raise SystemExit('Windows did not start')
    time.sleep(10); do('ping')
    L = 'MNOPQRST'
    if NAME == 'hdd':
        for x, l in zip(sata, L): scenario('disk ' + x[0], {'SSD4': ssd, 'AUTO': auto}.get(x[0], hdd), x[0], l)
    if NAME == 'diag':
        for x, l in zip(sata, L): scenario('diag ' + x[0], diag, x[0], l)
    if NAME == 'task':
        for x, l in zip(sata, L): scenario('task ' + x[0], task, x[0], l)
    if NAME == 'usbs':
        for i in range(7):
            for x, l, t in zip(sata, 'VWY', (3, 5, 4)):
                if not resets: scenario('usb %s %d' % (x[0], i), usb, x[0], l, t)
    if NAME == 'unplug':
        for x, l in zip(sata, 'VW'):
            scenario('unplug ' + x[0], unplug, x[0], l)
            if resets: break
    if NAME == 'busy':
        for x, l in zip(sata, L): scenario('busy ' + x[0], busy, x[0], l)
    if NAME == 'again':
        for x, l in zip(sata, L): scenario('again ' + x[0], again, x[0], l)
    if NAME in ('grow', 'long'):
        for x, l in zip(sata, L): scenario('grow ' + x[0], grow, x[0], l)
    if NAME == 'freed':
        for x, l in zip(sata, L): scenario('freed ' + x[0], freed, x[0], l)
    if NAME == 'cut':
        for x, l in zip(cuts, L): scenario('cut ' + x[0], cut, x[0], l)
        for x, l, t in zip(sata, 'VWY', (3, 5, 4)): scenario('usb ' + x[0], usb, x[0], l, t)
except (SystemExit, queue.Empty) as e: say('END', repr(e)); code = 1
screen('end')
try: ps('Stop-Computer -Force', 20)
except Exception: pass
t = time.time()
try: q.wait(180); rec('Windows shut down in', '%d s' % (time.time() - t))
except subprocess.TimeoutExpired:
    rec('SHUTDOWN', 'NOT FINISHED after 180 s'); code = 1; screen('shutdown'); mon('nmi'); time.sleep(150); screen('shutdown-nmi'); mon('quit'); time.sleep(3); q.kill()
json.dump(results, open(OUT + '/results.json', 'w'), indent=1); print('\n==== RESULTS', NAME); [print(a, ':', b) for a, b in results]; sys.exit(code)
