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
        put('big/immutable.bin', mb // 100, 2003); ok('chattr', '+i', m + '/big/immutable.bin'); os.mkdir(m + '/boot'); put('boot/kernel', mb // 100, 2004)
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
    return bad
def photo(serial, tag, skip=(), leaks=False):
    """What is on the disk now: e2fsck after the replay of the journal, contents of all files, fragments"""
    p = '%s/%s.%s.img' % (W, serial, tag); part('%s/%s.raw' % (W, serial), p, SIZE[serial]); 
    j = 'needs_recovery' in sh('dumpe2fs', '-h', p).stdout
    if j: sh('e2fsck', '-y', '-E', 'journal_only', p)
    r = sh('e2fsck', '-fn', p); t = r.stdout
    if r.returncode: open('%s/%s.%s.fsck' % (OUT, serial, tag), 'w').write(t); say(t[-1500:])
    if r.returncode and leaks: r2 = sh('e2fsck', '-fy', p); say('repair', r2.returncode)
    with Mounted(p) as m: bad = compare(m, WANT[serial], skip); fr = frags(m)
    os.remove(p); rec('photo %s %s' % (serial, tag), 'e2fsck=%d%s files=%d different=%d %s | fragments %s' % (r.returncode, ' (journal replayed)' if j else '', len(WANT[serial]), len(bad), bad[:5], ' '.join('%s=%d' % (k.split('/')[1].split('.')[0], v) for k, v in fr.items())))
    return r.returncode, bad, fr
def rec(what, value): say('##', what, ':', value); results.append((what, value))

# ---- virtual machine
def mon(cmd):
    s = socket.socket(socket.AF_UNIX); s.settimeout(10); s.connect(W + '/mon'); o = b''
    try:
        while not o.endswith(b'(qemu) '): o += s.recv(4096)
        s.sendall(cmd.encode() + b'\n'); o = b''
        while not o.endswith(b'(qemu) '): o += s.recv(4096)
    except socket.timeout: pass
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
    if q.poll() is not None: say('QEMU has ended, exit code', q.returncode, '(0: Windows was shut down)'); raise SystemExit('no virtual machine')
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
def busy(serial, l):
    """The same file is moved, written, read, made longer and shorter, while others are created and deleted."""
    attach(serial, l); rec('churn alone ' + serial, do('churn', l + ':\\big\\churn.bin', 45, 1, t=200)); n = [start('churn', l + ':\\big\\churn.bin', 40, 5), start('load', l + ':', 40, 4, 1), start('shuffle', l, l + ':\\', 40, 3, 1)]; time.sleep(8)
    for i in range(3): out(EXE + ' %s:' % l)
    r = wait(n[0], 200, 'churn'); rec('churn ' + serial, r); rec('load ' + serial, wait(n[1], 200, 'load')); rec('shuffle ' + serial, wait(n[2], 200, 'shuffle')); m = re.search(r'sha=(\w+)', r)
    if m: WANT[serial]['big/churn.bin'] = m[1]
    rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'after')
def auto(serial, l):
    """the weekly task: it must be registered, run as the system, and choose by itself"""
    n = attach(serial, l); q = "(schtasks /query /tn Ext2Fsd\\Optimize /xml) -join ' '"; go = "schtasks /run /tn Ext2Fsd\\Optimize; Start-Sleep 3; foreach ($i in 1..60) { if ((Get-ScheduledTask Optimize).State -ne 'Running') { break }; Start-Sleep 1 }; 'result ' + (Get-ScheduledTask Optimize | Get-ScheduledTaskInfo).LastTaskResult"
    rec('install', out(EXE + ' /INSTALL')); say(ps(q)); rec('exclude', out(EXE + ' %s: /EXCLUDE' % l)); rec('auto, excluded', out(EXE + ' /AUTO')); rec('include', out(EXE + ' %s: /INCLUDE' % l))
    rec('windows task disabled', ps("Get-ScheduledTask ScheduledDefrag | %% State; Disable-ScheduledTask ScheduledDefrag \\Microsoft\\Windows\\Defrag\\ | Out-Null; & '%s' /AUTO" % EXE)); rec('windows task enabled', ps("Enable-ScheduledTask ScheduledDefrag \\Microsoft\\Windows\\Defrag\\ | %% State; (Get-ScheduledTask ScheduledDefrag).Settings.MaintenanceSettings | Out-String"%()))
    lock = "$m = New-Object Threading.Mutex($true, 'Global\\VolFormatOptimize-Disk%s'); & '%s' %s; \"exit $LASTEXITCODE\""; rec('already in use, by hand', ps(lock % (n, EXE, l + ': /D'))); rec('already in use, automatic', ps(lock % (n, EXE, '/AUTO')))
    rec('task run', ps(go, 200)); rec('after the task', out(EXE + ' %s: /A' % l)); rec('auto again', out(EXE + ' /AUTO')); rec('settings', ps("reg query HKLM\\SOFTWARE\\Ext2Fsd /s")); verify(serial, l); do('flush', l); photo(serial, 'after the task')
    rec('defrag.com', ps("Copy-Item %s C:\\Windows\\System32\\defrag.com; cmd /c defrag %s: /A; Remove-Item C:\\Windows\\System32\\defrag.com" % (EXE, l)))
    # another system has mounted the volume while Windows was hibernated
    with open('%s/%s.raw' % (W, serial), 'r+b') as g: g.seek((1 << 20) + 1024 + 0x34); c = struct.unpack('<H', g.read(2))[0]; g.seek((1 << 20) + 1024 + 0x34); g.write(struct.pack('<H', c + 1)); g.flush(); os.fsync(g.fileno())
    rec('changed by another system', out(EXE + ' %s: /D' % l)); rec('uninstall', out(EXE + ' /UNINSTALL')); rec('task left', ps(q))
def ssd(serial, l):
    attach(serial, l); used = lambda: os.stat('%s/%s.raw' % (W, serial)).st_blocks // 2048; u = used(); [out('defrag.exe %s: %s /V' % (l, o)) for o in ('/A', '/O', '/L')]; rec('Optimize-Volume ReTrim', ps("try { Optimize-Volume -DriveLetter %s -ReTrim -Verbose -ErrorAction Stop 4>&1 | Out-String } catch { 'ERR ' + $_ }" % l, 200)); rec('MB on the host before the trim', '%d then %d' % (u, used())); rec('SSD ' + serial, out(EXE + ' %s:' % l)); do('flush', l); rec('MB on the host after', used()); verify(serial, l); photo(serial, 'trimmed'); rec('SSD /L ' + serial, out(EXE + ' %s: /L' % l)); rec('SSD /F ' + serial, out(EXE + ' %s: /D /V' % l)); verify(serial, l); photo(serial, 'after')
def usb(serial, l, sec):
    k = plug(serial, l); rec('USB ' + serial, out(EXE + ' %s:' % l)); n = start('shuffle', l, l + ':\\', 30, 3, 0); time.sleep(sec); pull(k); photo(serial, 'pulled', leaks=True); rec('shuffle ' + serial, wait(n, 150, 'move during the unplug')); wait_gone(l); time.sleep(3)
    k = plug(serial, l); rec('USB again ' + serial, out(EXE + ' %s: /D' % l)); rec('dismount ' + serial, do('dismount', l, t=90)); photo(serial, 'after', leaks=True); pull(k); wait_gone(l)
def cut(serial, l):
    """cuts.py examines the log of the disk writes later"""
    attach(serial, l); rec('Ext2Defrag ' + serial, out(EXE + ' %s:' % l)); rec('shuffle ' + serial, do('shuffle', l, l + ':\\', 12, 2, 0, t=200)); rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'dismounted')

sata = [('CH2T', 200, 'ext2', 4096, ''), ('CHNT', 200, 'ext4', 1024, '^has_journal'), ('CH2', 200, 'ext2', 4096, ''), ('CHN', 200, 'ext4', 1024, '^has_journal'), ('CH4T', 200, 'ext4', 4096, 'metadata_csum'), ('CH3T', 200, 'ext3', 1024, '')]
cuts = []
def churn(serial, l, r=0):
    attach(serial, l)
    for seed in range(1 + r, 6 + r): rec('churn %d %s' % (seed, serial), do('churn', l + ':\\big\\churn.bin', 40, seed, t=200))
    rec('append ' + serial, do('append', l + ':\\append.bin', 60, 1, t=200))
    rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'after', skip=('big/churn.bin',))
for i, x in enumerate(sata + cuts): make(*x, i + 1)
for x in cuts: shutil.copy('%s/%s.raw' % (W, x[0]), '%s/%s.start' % (W, x[0]))
c = ['qemu-system-x86_64', '-enable-kvm', '-machine', 'pc', '-cpu', 'host,pmu=off,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_time', '-smp', '4', '-m', '6G', '-drive', 'if=ide,index=0,format=raw,file=%s/win.raw,cache=unsafe' % W, '-device', 'ich9-ahci,id=ahci', '-device', 'qemu-xhci,id=xhci',
     '-nic', 'none', '-vga', 'std', '-display', 'none', '-chardev', 'socket,id=ser,path=%s/ser,server=on,wait=off,logfile=%s/serial.log' % (W, OUT), '-serial', 'chardev:ser', '-monitor', 'unix:%s/mon,server,nowait' % W, '-rtc', 'base=localtime']
if os.path.exists(W + '/v.fd'): c += ['-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd', '-drive', 'if=pflash,format=raw,file=%s/v.fd' % W]
c += ['-device', 'ich9-ahci,id=ahci2']
for i, x in enumerate(sata ): s = x[0]; c += ['-drive', 'if=none,id=s%d,format=raw,file=%s/%s.raw,cache=writeback,discard=unmap' % (i, W, s), '-device', 'ide-hd,bus=ahci%s.%d,drive=s%d,serial=%s,rotation_rate=%d%s' % ('2' if i > 5 else '', i % 6, i, s, 1 if s.endswith('T') else 7200, '' if s.endswith('T') else ',discard_granularity=0')]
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
    say('trim', ps("fsutil behavior query DisableDeleteNotify"))
    for r in range(2 if NAME == 'long' else 1):
        for x, l in zip(sata, L): scenario('churn ' + x[0], churn, x[0], l, r * 5)
except (SystemExit, queue.Empty) as e: say('END', repr(e)); code = 1
screen('end')
try: ps('Stop-Computer -Force', 20)
except Exception: pass
try: q.wait(90)
except subprocess.TimeoutExpired: mon('quit'); time.sleep(3); q.kill()
json.dump(results, open(OUT + '/results.json', 'w'), indent=1); print('\n==== RESULTS', NAME); [print(a, ':', b) for a, b in results]; sys.exit(code or int(resets > 0))
