#!/usr/bin/env python3
"""run.py NAME : tests one build of the driver in the VM, with real unplugs of an emulated USB key."""
import base64, hashlib, json, lzma, os, queue, re, shutil, socket, struct, subprocess, sys, threading, time
W, OUT, NAME = '/mnt/w', 'out', sys.argv[1]
T0 = time.time(); results = []; resets = 0

def say(*a):
    l = '%7.1f ' % (time.time() - T0) + ' '.join(str(x) for x in a); print(l, flush=True); open(OUT + '/log.txt', 'a').write(l + '\n')
def data(seed, n): return bytes((i * 31 + seed * 7 + (i >> 8) * 13 + (i >> 16)) & 255 for i in range(n))
def sh(*c): return subprocess.run(c, capture_output=True, text=True, errors='replace')
class Hang(Exception): pass

# ---- disks
def disk(serial, model, sig):
    b = bytearray(lzma.open('disks/%s.raw.xz' % model.replace('NT', 'E3')).read()); b[440:444] = struct.pack('<I', 0x5E570000 + sig)
    if model == 'NT': # NTFS, to compare
        with open(W + '/fs', 'wb') as g: g.truncate(48 << 20)
        x = sh('mkntfs', '-F', '-Q', '-q', '-s', '512', '-p', '2048', '-H', '255', '-S', '63', W + '/fs'); assert x.returncode == 0, x.stderr
        b[450] = 7; b[1 << 20:49 << 20] = open(W + '/fs', 'rb').read()
    f = '%s/%s.raw' % (W, serial); m = '/dev/shm/d/%s.raw' % serial; os.makedirs('/dev/shm/d', exist_ok=True); open(m, 'wb').write(b) # in memory: a slow disk of the host would look like a pause
    if os.path.lexists(f): os.remove(f)
    os.symlink(m, f)
    if model not in ('JB', 'NT'):
        part(f, W + '/fs'); r = sh('tune2fs', '-U', 'random', W + '/fs'); assert r.returncode == 0, r.stderr
        with open(f, 'r+b') as g: g.seek(1 << 20); g.write(open(W + '/fs', 'rb').read())
def part(f, o):
    with open(f, 'rb') as a, open(o, 'wb') as b: a.seek(1 << 20); b.write(a.read(48 << 20))
def check(p):
    """Replays the journal as Linux would do, then checks everything."""
    f = sh('dumpe2fs', '-h', p).stdout; res = 'journal-empty'
    if 'needs_recovery' in f: j = sh('e2fsck', '-y', '-E', 'journal_only', p); res = 'journal-replayed(%d)' % j.returncode
    return sh('e2fsck', '-fn', p), res
def photo(serial, tag, files=()):
    """Copies the partition as it is on the disk now, and checks it with e2fsck and debugfs."""
    p = '%s/%s.%s.img' % (W, serial, tag); part('%s/%s.raw' % (W, serial), p); r, res = check(p); res = [res]
    if r.returncode: open('%s/%s.%s.fsck' % (OUT, serial, tag), 'w').write(r.stdout + r.stderr)
    for path, seed, n in files:
        if os.path.exists(W + '/x'): os.remove(W + '/x')
        sh('debugfs', '-R', 'dump /%s %s/x' % (path, W), p); got = open(W + '/x', 'rb').read() if os.path.exists(W + '/x') else None
        res.append(path + ('=absent' if got is None else '=ok' if got == data(seed, n) else '=wrong(%d bytes)' % len(got)))
    if r.returncode: subprocess.run(['xz', '-1', '-kc', p], stdout=open('%s/%s.%s.img.xz' % (OUT, serial, tag), 'wb'))
    os.remove(p); rec('photo %s %s' % (serial, tag), 'e2fsck=%d %s' % (r.returncode, ' '.join(res)))
def rec(what, value): say('##', what, ':', value); results.append((what, value))

# ---- virtual machine
def mon(cmd):
    if q.poll() is not None: raise SystemExit('QEMU stopped: %s' % q.returncode)
    s = socket.socket(socket.AF_UNIX); s.settimeout(10); s.connect(W + '/mon'); o = b''
    def more():
        d = s.recv(4096)
        if not d: raise SystemExit('QEMU closed the monitor')
        return d
    try:
        while not o.endswith(b'(qemu) '): o += more()
        s.sendall(cmd.encode() + b'\n'); o = b''
        while not o.endswith(b'(qemu) '): o += more()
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
            if 'STALL' in l: say(l); stalled.set()
            if 'WRONG' in l or 'TAIL' in l: say(l[:400])
            if 'COLLISION' in l: say(l); collisions.append(l)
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
    for i in range(10 if FAULTS else 0):
        if f.upper().startswith('EXT'): break
        time.sleep(3); f = do('format', letter, t=60)
    if not f.upper().startswith('NTFS' if serial.startswith('NTF') else 'EXT'): raise Exception('attach %s: file system %s' % (serial, f))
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
def saved(serial, l, waits):
    """What is on the disk after a flush, a close, and some seconds without doing anything."""
    N = 300000; do('mkdir', l + ':\\d'); do('write', l + ':\\d\\f1', 1, N, 'keep'); photo(serial, '1-file-flushed', [('d/f1', 1, N)]); do('close', l + ':\\d\\f1')
    do('write', l + ':\\d\\f2', 2, N, 'close'); photo(serial, '2-closed', [('d/f2', 2, N)])
    for s in waits: time.sleep(s); photo(serial, '3-closed-then-%ds' % s, [('d/f2', 2, N)])
    say('flush volume', do('flush', l)); photo(serial, '4-volume-flushed', [('d/f1', 1, N), ('d/f2', 2, N)])
def key(serial, l):
    k = plug(serial, l); saved(serial, l, [12]); N = 300000; do('write', l + ':\\d\\f3', 3, N, 'close'); pull(k); photo(serial, '5-pulled-after-close', [('d/f%d' % i, i, N) for i in (1, 2, 3)]); wait_gone(l)
def rounds(keys, n):
    for i in range(1, n + 1):
        for s, l in keys:
            k = plug(s, l); old = [do('read', '%s:\\r%d' % (l, j), 100 + j, 1000 * j, quiet=True) for j in range(1, i)]
            do('write', '%s:\\r%d' % (l, i), 100 + i, 1000 * i, 'close', quiet=True); pull(k); photo(s, 'round%d' % i, [('r%d' % j, 100 + j, 1000 * j) for j in range(1, i + 1)])
            say('read back by Windows:', old); wait_gone(l)
def busy(serial, l):
    k = plug(serial, l); n = start('load', l + ':', 20, 4, 0); time.sleep(6); pull(k); photo(serial, '1-pulled-while-writing')
    rec('load on ' + serial, wait(n, 150, 'load during the unplug')); wait_gone(l); time.sleep(5); do('ping')
    k = plug(serial, l); rec('write after replug ' + serial, do('write', l + ':\\after', 9, 5000, 'close')); pull(k); wait_gone(l)
def fixed(serial, l): say('hotplug', do('hotplug', attach(serial, l))); saved(serial, l, [8, 20]); rec('dismount ' + serial, do('dismount', l, t=90)); photo(serial, '5-dismounted', [('d/f1', 1, 300000), ('d/f2', 2, 300000)])
def load(serial, l):
    attach(serial, l); rec('small files ' + serial, do('small', l + ':\\small', 1000, t=300)); n = start('load', l + ':', 90, 6, 1); rec('load ' + serial, wait(n, 200, 'load'))
    rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'after-load')
def folder(serial, l):
    k = plug(serial, l)
    for n in (40, 80, 90, 400): rec('folder of %d files on %s' % (n, serial), do('small', '%s:\\n%d' % (l, n), n, t=300))
    pull(k); photo(serial, 'after-folders'); wait_gone(l)
def cut(serial, l):
    """Files are flushed one by one, then a load. cuts.py examines the log of the disk writes later."""
    attach(serial, l); do('mkdir', l + ':\\d')
    for i in range(1, 25): r = do('write', l + ':\\d\\k%d' % i, 200 + i, 3777 * i, 'keep', quiet=True); say(i, r) if r.startswith('EXCEPTION') else mark(serial, 'd/k%d' % i, 200 + i, 3777 * i)
    rec('small files ' + serial, do('small', l + ':\\small', 300, t=300))
    n = start('load', l + ':', 60, 6, 1); time.sleep(20); shutil.copy('%s/%s.raw' % (W, serial), '%s/R%s.raw' % (W, serial)); time.sleep(3); photo(serial, 'during-load'); rec('load ' + serial, wait(n, 200, 'load'))
    for i in range(1, 25): do('close', l + ':\\d\\k%d' % i, quiet=True)
    rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'dismounted')
def mark(serial, path, seed, n):
    with open('%s/%s.log' % (W, serial), 'rb') as f: h = struct.unpack('<QQQL', f.read(28))
    marks.setdefault(serial, []).append((h[2], path, seed, n)); json.dump(marks, open(W + '/marks.json', 'w'))
def replay(serial, l):
    """A copy taken during a load is recovered by the driver itself."""
    photo(serial, 'before-recovery'); k = plug(serial, l); rec('write after recovery ' + serial, do('write', l + ':\\after', 9, 5000, 'close')); rec('dismount ' + serial, do('dismount', l, t=90)); photo(serial, 'after-recovery', [('after', 9, 5000)] + [(p, s, n) for _, p, s, n in marks.get(serial[1:], [])]); pull(k)
marks = {}
def stall(n):
    """Many short loads on USB keys. Names that stay after a delete: a memory dump shows who keeps them open."""
    for i in range(1, n + 1):
        s = 'STL%d' % i; disk(s, 'E4' if i % 6 == 0 else 'E3', 100 + i); k = plug(s, 'V'); collisions.clear(); j = start('load', 'V:', 10, 4, 0); t = time.time()
        while time.time() - t < 14 and j not in replies:
            time.sleep(.02)
            if len(collisions) > 3: raise Hang('collision in round %d %s' % (i, s))
        rec('round %d %s' % (i, s), wait(j, 200, 'load')); pull(k); wait_gone('V'); photo(s, 'after'); os.remove('/dev/shm/d/%s.raw' % s)
def reset(n):
    """The key stops answering during a load, until Windows resets it."""
    for i in range(1, n + 1):
        nt = i % 4 == 0; s = ('NTF%d' if nt else 'RST%d') % i; disk(s, 'NT' if nt else 'E4' if i % 3 == 0 else 'E3', 200 + i); k = plug(s, 'V'); j = start('load', 'V:', 32, 3, 0); c = start('nocache', 'V:\\nocache.bin', 32); time.sleep(3 + i % 5 * .37)
        open('/tmp/drop', 'w').close(); t = time.time()
        while os.path.exists('/tmp/drop') and time.time() - t < 20: time.sleep(.01)
        say('answer dropped' if not os.path.exists('/tmp/drop') else 'nothing to drop')
        r = wait(j, 150, 'load, round %d %s' % (i, s)); rec('round %d %s' % (i, s), r); rec('no cache %d %s' % (i, s), wait(c, 60, 'no cache, round %d %s' % (i, s)))
        try: rec('write after ' + s, do('write', 'V:\\after%d' % i, 9, 5000, 'close', t=60))
        except Hang: raise Hang('write after the reset, round %d' % i)
        pull(k); wait_gone('V')
        if not nt: photo(s, 'after')
        f = '%s/%s.after.fsck' % (OUT, s)
        if os.path.exists(f): print(open(f).read()[:3000]); os.remove(f)
        os.remove('/dev/shm/d/%s.raw' % s)
def names(model):
    """Files and folders get other names, also on a full volume: each one must keep exactly one name."""
    s = 'NAM' + model; disk(s, model, 500 + int(model[1])); k = plug(s, 'V')
    rec('names ' + s, ps(r"""$e=@(); function t($n,$b){ try { & $b } catch { $script:e += "$n $($_.Exception.InnerException.Message)" } }
foreach($d in 'a','b','a\sub') { [void][IO.Directory]::CreateDirectory("V:\$d") }
foreach($i in 1..60) { [IO.File]::WriteAllText("V:\a\file$i", "text $i") }
foreach($i in 1..10) { t "longer $i" { [IO.File]::Move("V:\a\file$i", "V:\a\$('a much longer name ' * 6)$i") } }
foreach($i in 11..20) { t "capital $i" { [IO.File]::Move("V:\a\file$i", "V:\a\FILE$i") } }
foreach($i in 21..30) { t "folder $i" { [IO.File]::Move("V:\a\file$i", "V:\b\file$i") } }
foreach($i in 31..35) { t "replace $i" { [IO.File]::Replace("V:\a\file$i", "V:\a\file$($i+5)", [NullString]::Value) } }
t 'move folder' { [IO.Directory]::Move('V:\a\sub', 'V:\b\sub2') }; t 'rename folder' { [IO.Directory]::Move('V:\b\sub2', 'V:\b\Sub2') }
$n=0; try { while ($n -lt 60000) { [IO.File]::WriteAllBytes("V:\full$n", (New-Object byte[] $(if ($n -lt 46) { 1MB } else { 1KB }))); $n++ } } catch { $m = $_.Exception.InnerException.Message }
foreach($i in 41..60) { t "full $i" { [IO.File]::Move("V:\a\file$i", "V:\a\$('n' * 200)$i") } }
$a = [IO.Directory]::GetFiles('V:\a').Count; $b = [IO.Directory]::GetFiles('V:\b').Count; $w = 0
foreach($f in [IO.Directory]::GetFiles('V:\a') + [IO.Directory]::GetFiles('V:\b')) { if ([IO.File]::ReadAllText($f) -notmatch '^text \d+$') { $w++ } }
"filled with $n files ($m); files in a: $a of 45, in b: $b of 10, wrong: $w, folder: $([IO.Directory]::GetDirectories('V:\b') -join ','); errors: $($e.Count) $(($e | group { $_ -replace '^(.*?) ?\d* (.*)$','$1: $2' } | % { "$($_.Count) x $($_.Name)" }) -join ' / ')" """, 300))
    rec('dismount ' + s, do('dismount', 'V', t=120)); pull(k); wait_gone('V'); photo(s, 'after'); os.remove('/dev/shm/d/%s.raw' % s)
def faults(): return ps(r"""$b=[byte[]](Get-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd).Faults; $n='request','cache read','pin','extent','stash','reserve used','commit waited','ABORTED','commit put off','dismount refused','file write','pool','list','irp','mdl','single read'; if ($b) { (0..15 | % { "$($n[$_])=$([BitConverter]::ToInt32($b, 4*$_))" }) -join ', ' } else { 'none' }""")
def memory(n):
    """A driver where memory is missing from time to time (faults.h). Once the dismount is accepted, everything must be on the disk."""
    for i in range(1, n + 1):
        if time.time() - T0 > 3600: break
        s = 'MEM%d' % i; disk(s, 'E3' if i % 3 == 0 else 'E4', 600 + i); k = plug(s, 'V'); j = start('load', 'V:', 12, 3, 0); files = []; refused = []
        for x in range(1, 13):
            r = do('write', 'V:\\m%d' % x, x, 20000 * x, 'close', quiet=True)
            if not r.startswith('EXCEPTION'): files.append(('m%d' % x, x, 20000 * x))
            else: say('write', x, r)
            time.sleep(.7)
        rec('memory %d load' % i, wait(j, 200, 'load, memory %d' % i)[:300]); t = time.time()
        for x in range(12):
            r = do('dismount', 'V', t=120)
            if r.count('ok') == 2: break
            refused.append(r); time.sleep(2)
        rec('memory %d' % i, '%d files of 12 accepted, dismount %s after %.0f s, refused before: %s' % (len(files), r, time.time() - t, refused)); photo(s, 'dismounted', files); pull(k); wait_gone('V'); os.remove('/dev/shm/d/%s.raw' % s)
    rec('faults', faults()); rec('lost writes in the System log', ps(r'''$e = Get-WinEvent -FilterHashtable @{LogName='System'; Id=26,50,140,141} -EA SilentlyContinue; "$(@($e).Count) $(($e | select -First 5 | % { "$($_.ProviderName) $($_.Id) $($_.Message)" }) -join ' / ')"'''))
def swap(rounds):
    """Another disk in the same reader during a load. What was waiting must not reach the new disk. Each letter is a round:
    i: at once, which only an emulated reader can do; g: one second without a disk; d: the same while a request has no answer; n: NTFS, at once; m: NTFS, one second; q: NTFS, like d."""
    for i, w in enumerate(rounds, 1):
        nt = w in 'nmq'; s, o = ('NTFS%d' if nt else 'SWA%d') % i, 'SWB%d' % i; model = 'E3' if i % 3 == 0 else 'E4'; disk(s, 'NT' if nt else model, 300 + i); disk(o, model, 400 + i); opts = ['-O', '^extents,^64bit,^metadata_csum'] if model == 'E3' else []
        r = sh('env', 'PIECE=1', 'python3', 'mk.py', W + '/new', *opts); assert r.returncode == 0, r.stderr
        with open('%s/%s.raw' % (W, o), 'r+b') as g: g.seek(1 << 20); g.write(open(W + '/new', 'rb').read())
        first = open('%s/%s.raw' % (W, o), 'rb').read(); old = tree(o); k = plug(s, 'V'); j = start('load', 'V:', 25, 3, 0); time.sleep(4 + i % 4 * .41)
        if w in 'dq': open('/tmp/drop', 'w').close(); time.sleep(3)
        if os.path.exists('/tmp/cmds'): os.remove('/tmp/cmds')
        open('/tmp/trace', 'w').close(); time.sleep(.3); t = time.time()
        if w in 'gdmq': mon('eject -f d' + k); time.sleep(1)
        mon('change d%s %s/%s.raw raw' % (k, W, o)); u = time.time(); time.sleep(.5); w in 'dq' or os.remove('/tmp/trace'); rec('swap %d %s' % (i, w), '%s, load: %s' % (model, wait(j, 200, 'load, swap %d' % i)[:400]))
        if os.path.exists('/tmp/trace'): os.remove('/tmp/trace') # with a request that has no answer, all comes after the reset, 20 s later
        c = [x.split() for x in open('/tmp/cmds').read().splitlines()] if os.path.exists('/tmp/cmds') else []; a = next((y for y, x in enumerate(c) if x[5] != '0' and float(x[0]) + float(x[1]) / 1e3 >= t - .01), len(c))
        say('commands, swap %d, taken out at 0 and new disk before %.1f ms:' % (i, (u - t) * 1e3)); [print('    %9.2f ms' % ((float(x[0]) - t) * 1e3), *x[1:]) for x in c[max(0, a - 4):a + (60 if w in 'dq' else 16)]]
        if os.path.exists('/tmp/drop'): os.remove('/tmp/drop')
        time.sleep(8); rec('new disk in round %d' % i, do('exists', 'V', t=90)); pull(k); time.sleep(5)
        now = open('%s/%s.raw' % (W, o), 'rb').read(); z = [y for y in range(0, len(now), 512) if now[y:y + 512] != first[y:y + 512]]; rec('sectors changed on the new disk, round %d' % i, '%d %s' % (len(z), [y // 512 for y in z[:12]]))
        nt or photo(s, 'old'); photo(o, 'new'); new = tree(o); d = [x for x in old if new.get(x) != old[x]]
        rec('files of the new disk, round %d' % i, '%d, changed by the other volume: %d %s' % (len(old), len(d), d[:5]))
        for x in (s, o): os.remove('/dev/shm/d/%s.raw' % x)
def tree(serial):
    """Every file that Linux has put on the disk, as Linux sees it after a recovery."""
    p = '%s/%s.tree' % (W, serial); m = W + '/mt'; os.makedirs(m, exist_ok=True); part('%s/%s.raw' % (W, serial), p); x = sh('mount', '-o', 'loop', p, m); res = {}
    if x.returncode == 0:
        for d, _, fs in os.walk(m):
            for f in fs:
                try: res[os.path.join(d, f)[len(m):]] = hashlib.md5(open(os.path.join(d, f), 'rb').read()).hexdigest()
                except OSError as e: res[os.path.join(d, f)[len(m):]] = str(e)
        sh('umount', m)
    else: say('mount', serial, x.stderr)
    os.remove(p); return res
def parts(b):
    """As Parts in agent.cs."""
    for i in range(0, len(b), 512):
        z = 0
        for c in b[i:i + 512]: z = (z * 31 + c + 1) & 0xffff
        yield '%04x' % z
def sums(serial, d):
    """What Linux finds on the disk, compared with the sums that the program has left in the folder."""
    p = '%s/%s.tree' % (W, serial); m = W + '/mt'; os.makedirs(m, exist_ok=True); part('%s/%s.raw' % (W, serial), p); x = sh('ntfs-3g', '-o', 'ro', p, m) if serial.startswith('NTF') else sh('mount', '-o', 'loop', p, m)
    if x.returncode: return 'not mounted: ' + x.stderr[:200]
    bad = []; n = 0
    try:
        for l in open('%s/%s/manifest' % (m, d)):
            f, h, *t = l.split(); b = open('%s/%s/%s' % (m, d, f), 'rb').read(); n += 1
            if hashlib.sha256(b).hexdigest() != h:
                q = [i for i, v in enumerate(parts(b)) if not t or t[0][4 * i:4 * i + 4] != v]; bad.append('%s (%d bytes%s)' % (f, len(b), ', wrong sectors %s, %s' % (q[:12], [b[512 * i:512 * i + 8].hex() for i in q[:3]]) if t else ''))
    except (OSError, ValueError) as e: bad.append(str(e))
    finally: sh('umount', m); os.remove(p)
    return '%d files, wrong: %d %s' % (n, len(bad), bad[:5])
def tails():
    """Files that are made shorter, then longer, on internal disks and on USB keys, also with NTFS."""
    def once(s, l, u):
        rec('tails %s %d' % (s, u), do('tails', l + ':\\t%d' % u, 50, 8, u, t=240)); rec('dismount %s' % s, do('dismount', l, t=120)); rec('on the disk, %s %d' % (s, u), sums(s, 't%d' % u)); s.startswith('NTF') or photo(s, 'tails%d' % u)
    for s, _ in sata: attach(s, {'TSA4': 'P', 'TSA3': 'Q', 'NTFSA': 'N'}[s])
    for s, l in (('TSA4', 'P'), ('TSA3', 'Q')):
        for h in ('write', 'read'): rec('longer without a write, %s %s' % (s, h), do('length', l + ':\\len-' + h, 169144, h, t=60))
        rec('dismount ' + s, do('dismount', l, t=120)); photo(s, 'length'); p = W + '/len'; part('%s/%s.raw' % (W, s), p); sh('e2fsck', '-y', '-E', 'journal_only', p)
        for h in ('write', 'read'): sh('debugfs', '-R', 'dump /len-%s %s.x' % (h, p), p); b = open(p + '.x', 'rb').read(); rec('on the disk, %s len-%s' % (s, h), '%d bytes, %s' % (len(b), 'ok' if b == data(3, 100000) + bytes(69144) else 'WRONG')); os.remove(p + '.x')
        os.remove(p); rec('read again ' + s, do('read0', l + ':\\len-write', 169144))
    for u in range(3):
        for s, l in (('TSA4', 'P'), ('TSA3', 'Q'), ('NTFSA', 'N')): once(s, l, u)
    for s, m in (('TUS4', 'E4'), ('TUS3', 'E3'), ('NTFSU', 'NT')): disk(s, m, 700 + ord(s[-1])); k = plug(s, 'V'); [once(s, 'V', u) for u in range(4 if s == 'TUS3' else 1)]; pull(k); wait_gone('V'); os.remove('/dev/shm/d/%s.raw' % s)
def maps():
    """Files that are made longer by a program which maps them."""
    for s, l in (('NTFSA', 'N'), ('TSA4', 'P'), ('TSA3', 'Q')):
        attach(s, l); rec('maps ' + s, do('maps', l + ':\\maps', 12, t=90)); rec('dismount ' + s, do('dismount', l, t=120)); rec('on the disk, maps ' + s, sums(s, 'maps')); s.startswith('NTF') or photo(s, 'maps')
def keycut(serial, l):
    """Files are closed one after the other on a USB key. cuts.py cuts the power between a close and the commit, and during the commit."""
    k = 'c' + serial; mon('device_add usb-storage,bus=xhci.0,id=%s,drive=w%s,serial=%s,removable=on' % (k, serial, serial)); plugged.add(k); attach(serial, l); do('mkdir', l + ':\\d'); bad = []
    def files(a, b):
        for i in range(a, b):
            r = do('write', l + ':\\d\\c%d' % i, 300 + i, 1 + 2777 * i % 90001, 'close', quiet=True); bad.append((i, r)) if r.startswith('EXCEPTION') else mark(serial, 'd/c%d' % i, 300 + i, 1 + 2777 * i % 90001)
            if i % 3 == 0: do('write', l + ':\\d\\x%d' % i, i, 30000, 'close', quiet=True) # deleted later: its blocks are used again
            if i % 3 == 2: do('delete', l + ':\\d\\x%d' % (i - 2), quiet=True)
            if i % 12 == 6: time.sleep(1.3)
            if i % 12 == 11: time.sleep(7) # the commit
    files(0, 42); shutil.copy('%s/%s.raw' % (W, serial), '%s/R%s.raw' % (W, serial)); old = [(p, s, n) for _, p, s, n in marks.get(serial, [])]
    rec('small files ' + serial, do('small', l + ':\\small', 300, t=300)) # more than the journal can keep
    for i in range(0, 300, 20): mark(serial, 'small/p%d' % i, 7, 2000)
    files(42, 84); rec('closed files ' + serial, '%d, refused %s' % (len(marks.get(serial, [])), bad[:3]))
    n = start('load', l + ':', 10, 4, 1); files(84, 90); rec('load ' + serial, wait(n, 150, 'load')); rec('dismount ' + serial, do('dismount', l, t=120))
    photo(serial, 'dismounted', [(p, s, n) for _, p, s, n in marks.get(serial, [])]); pull(k); wait_gone(l)
    photo('R' + serial, 'before-recovery', old); k = plug('R' + serial, l); rec('write after recovery ' + serial, do('write', l + ':\\after', 9, 5000, 'close')); rec('dismount R' + serial, do('dismount', l, t=90)); photo('R' + serial, 'after-recovery', [('after', 9, 5000)] + old); pull(k); wait_gone(l)
def mapclose():
    """A file is locked while Windows makes it longer for a mapping. Other threads close, rename and write the same files."""
    def once(s, l, n):
        r = do('mapclose', l + ':\\mc', n, t=n + 90); rec('mappings and closes ' + s, r)
        if 'threads: none' not in r: raise Hang('mappings and closes on ' + s)
        rec('dismount ' + s, do('dismount', l, t=120)); s.startswith('NTF') or photo(s, 'mappings-and-closes')
    for s, l in (('NTFSA', 'N'), ('TSA4', 'P'), ('TSA3', 'Q')): attach(s, l); once(s, l, 40)
    for s, m in (('MCU4', 'E4'), ('MCU3', 'E3')): disk(s, m, 800 + int(s[-1])); k = plug(s, 'V'); once(s, 'V', 60); pull(k); wait_gone('V'); os.remove('/dev/shm/d/%s.raw' % s)
def aimed(model):
    """One chosen failure at a time (aims.h), on a USB key."""
    s = 'AIM' + model[1]; disk(s, model, 900 + int(model[1])); k = plug(s, 'V'); aim = lambda i: do('isdir', 'V:\\aim%d' % i, quiet=True); files = []
    hits = lambda: ps(r"$b=[byte[]](Get-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Services\Ext2Fsd).Aims; if ($b) { (0..7 | % { [BitConverter]::ToInt32($b, 4*$_) }) -join ' ' } else { 'none' }")
    def put(f, seed, n, mode='keep'):
        r = do('write', 'V:\\' + f.replace('/', '\\'), seed, n, mode, quiet=True)
        if r == 'ok': files.append((f, seed, n)); mode == 'keep' and do('close', 'V:\\' + f.replace('/', '\\'), quiet=True)
        return r[:90]
    for d in ('big', 'full'): do('mkdir', 'V:\\' + d)
    for i, f in enumerate(('file1', 'file2', 'x', 'full/f', 'big/p7')): put(f, 50 + i, 3000 + i)
    for i in range(300): do('write', 'V:\\big\\q%d' % i, 1, 10, 'close', quiet=True)
    rec('dismount ' + s, do('dismount', 'V', t=120)); [do('isdir', 'V:\\' + d, quiet=True) for d in ('big', 'full')]; do('read', 'V:\\x', 52, 3002, quiet=True); aim(1)
    r = ps(r"""function t($n,$b){ try { & $b; "$n accepted" } catch { "$n refused: $($_.Exception.InnerException.Message)" } }
(t 'new file1' { [IO.File]::Open('V:\file1','CreateNew').Close() }), (t 'new big\p7' { [IO.File]::Open('V:\big\p7','CreateNew').Close() }), (t 'rename x to file2' { [IO.File]::Move('V:\x','V:\file2') }), (t 'rename x to big\p7' { [IO.File]::Move('V:\x','V:\big\p7') }), (t 'delete a folder that is not empty' { [IO.Directory]::Delete('V:\full') }) -join '; '""")
    aim(0); rec('1 directory not read ' + s, r); rec('1 names ' + s, ps(r"""(('V:\','file1'),('V:\','file2'),('V:\','x'),('V:\','full'),('V:\big\','p7') | % { $n=$_[1]; "$n=$(@([IO.Directory]::GetFileSystemEntries($_[0]) | ? { $_.EndsWith('\' + $n) }).Count)" }) -join ' '""")); photo(s, '1', files)
    aim(2); rec('2 cache without memory ' + s, put('w1', 60, 5000) + '; then: ' + put('w2', 61, 5000)); aim(0)
    for a, what in ((3, 'final place'), (4, 'larger than the journal'), (6, 'larger, without a failure')):
        h = hits(); b = [put('b%d-%d' % (a, i), 100 * a + i, 3000 + i, 'keep' if a == 3 else 'close') for i in range(6)]; aim(a); # closed, so only in the log
        r = [put('h%d-%d' % (a, i), 100 * a + 50 + i, 3000 + 400 * i) for i in range(40)]; x = do('flush', 'V', t=90); aim(0); r += [put('i%d-%d' % (a, i), 100 * a + i, 2000 + i) for i in range(5)]
        rec('%d %s %s' % (a, what, s), 'failures (0 to 7) before: %s, now: %s; first %s, then %d of 45 written and flushed, %s; volume: %s' % (h, hits(), set(b), r.count('ok'), [(i, z) for i, z in enumerate(r) if z != 'ok'][:3], x)); photo(s, str(a), files)
        y = [do('dismount', 'V', t=120) for _ in range(2)]; rec('dismount %d %s' % (a, s), y); photo(s, '%d-dismounted' % a, files) # mounted again by the next case, for the witness
    for a in (7, 5) if NAME == 'aimed' or model == 'E3' else (): # without the correction, the program is expected to hang
        aim(a)
        try: r = ps(r"""try { [IO.File]::WriteAllBytes('V:\m%d', (New-Object byte[] 5000)); $m = [IO.MemoryMappedFiles.MemoryMappedFile]::CreateFromFile('V:\m%d', 'Open', [NullString]::Value, 50000); $m.Dispose(); 'mapped' } catch { "refused: $($_.Exception.InnerException.Message)" }; (Get-Item V:\m%d).Length""" % (a, a, a), 60)
        except Hang as e: rec('%d section %s' % (a, s), 'HANG, %s' % e); screen('hang-%s-%d' % (s, a)); raise SystemExit('the program hangs')
        aim(0); rec('%d section %s' % (a, s), '%s; failures: %s' % (r, hits()))
    rec('dismount ' + s, do('dismount', 'V', t=120)); pull(k); wait_gone('V'); photo(s, 'end', files)
def race(serial, l):
    attach(serial, l); rec('renames ' + serial, do('race', l + ':\\race', 60, t=120)); rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'after-renames')
def gaps(t1, t2):
    """The trace of the emulated key around the silences of more than a second."""
    p = 0; ls = []
    for l in open(W + '/trace', errors='replace'):
        m = re.search(r'@(\d+\.\d+):', l)
        if m and t1 - 1 < float(m[1]) < t2 + 1: ls.append((float(m[1]), l.rstrip()[:170]))
    say('trace lines', len(ls))
    for i in range(1, len(ls)):
        if ls[i][0] - ls[i - 1][0] > 1:
            say('--- silence of %.2f s' % (ls[i][0] - ls[i - 1][0]))
            for _, l in ls[max(0, i - 60):i]: print('   ', l)
            print('    ----')
            for _, l in ls[i:i + 40]: print('   ', l)
stalled = threading.Event(); collisions = []
def journal(serial, l): attach(serial, l); rec('write with a damaged journal', do('write', l + ':\\forbidden', 5, 5000, 'close')); rec('dismount ' + serial, do('dismount', l, t=90)); photo(serial, 'after')

FAULTS = NAME in ('memold', 'memory', 'shortage'); BLOCKS = os.path.exists('blocks-only')
if BLOCKS: exec(open('blocks.py').read())
else:
    usb = [('KEY4', 'E4'), ('KEY3', 'E3'), ('KEY2', 'E2'), ('RND4', 'E4'), ('RND3', 'E3'), ('RND2', 'E2'), ('BSY4', 'E4'), ('BSY3', 'E3'), ('BSY2', 'E2'), ('DIR4', 'E4'), ('DIR3', 'E3'), ('DIR2', 'E2')]
    sata = [('FIX4', 'E4'), ('FIX3', 'E3'), ('LOAD4', 'E4'), ('LOAD3', 'E3'), ('JBAD', 'JB')]
    if NAME in ('aimed', 'aimold'): usb = []; sata = [('FIX4', 'E4')]
    if NAME in ('tails', 'mapold'): sata = [('TSA4', 'E4'), ('TSA3', 'E3'), ('NTFSA', 'NT')]
    cuts = [('CUT4', 'E4'), ('CUT3', 'E3'), ('CUTC', 'E4'), ('CUTK', 'E4')]; keys = [('CUK4', 'E4'), ('CUK3', 'E3')] if NAME == 'tails' else []
    if keys or NAME in ('aimed', 'aimold'): cuts = []
    if NAME == 'pulls': cuts = []; usb = [u for u in usb if u[0][:3] != 'DIR']; sata = [('FIX4', 'E4'), ('FIX3', 'E3')]
    mkfs = {'CUTC': ['-b', '4096', '-O', 'metadata_csum,64bit'], 'CUTK': ['-b', '1024', '-O', 'metadata_csum']}
    for i, (s, m) in enumerate(usb + sata + cuts + keys): disk(s, m, i + 1)
    for s, o in mkfs.items() if cuts else ():
        p = W + '/new'; open(p, 'wb').truncate(48 << 20); x = sh('mkfs.ext4', '-q', '-F', *o, p); assert x.returncode == 0, x.stderr
        os.makedirs(W + '/mp', exist_ok=True); x = sh('mount', '-o', 'loop', p, W + '/mp'); assert x.returncode == 0, x.stderr; os.mkdir(W + '/mp/linux'); sh('umount', W + '/mp')
        say(s, sh('dumpe2fs', '-h', p).stdout.replace('\n', '; ')); 
        with open('%s/%s.raw' % (W, s), 'r+b') as g: g.seek(1 << 20); g.write(open(p, 'rb').read())
if BLOCKS: keys = []
for s, _ in cuts + keys: shutil.copy('%s/%s.raw' % (W, s), '%s/%s.start' % (W, s))
c = ['/usr/bin/qemu-key' if os.path.exists('/usr/bin/qemu-key') else 'qemu-system-x86_64', '-enable-kvm', '-machine', 'pc', '-cpu', 'host', '-smp', '4', '-m', '6G', '-drive', 'if=ide,index=0,format=raw,file=%s/win.raw,cache=unsafe' % W, '-device', 'ich9-ahci,id=ahci', '-device', 'qemu-xhci,id=xhci', '-device', 'usb-ehci,id=ehci',
     '-nic', 'none', '-vga', 'std', '-display', 'none', '-chardev', 'socket,id=ser,path=%s/ser,server=on,wait=off,logfile=%s/serial.log' % (W, OUT), '-serial', 'chardev:ser', '-monitor', 'unix:%s/mon,server,nowait' % W, '-rtc', 'base=localtime']
if os.path.exists(W + '/v.fd'): c += ['-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd', '-drive', 'if=pflash,format=raw,file=%s/v.fd' % W]
for i, (s, m) in enumerate(sata): c += ['-drive', 'if=none,id=s%d,format=raw,file=%s/%s.raw,cache=writeback' % (i, W, s), '-device', 'ide-hd,bus=ahci.%d,drive=s%d,serial=%s' % (i, i, s)]
c += ['-msg', 'timestamp=on']
c += ['-device', 'ich9-ahci,id=ahci2', '-device', 'ich9-ahci,id=ahci3']
for i, (s, m) in enumerate(cuts): c += ['-blockdev', 'driver=file,node-name=f%d,filename=%s/%s.raw' % (i, W, s), '-blockdev', 'driver=raw,node-name=r%d,file=f%d' % (i, i), '-blockdev', 'driver=file,node-name=l%d,filename=%s/%s.log' % (i, W, s),
      '-blockdev', 'driver=blklogwrites,node-name=w%d,file=r%d,log=l%d,log-sector-size=512' % (i, i, i), '-device', 'ide-hd,bus=ahci%d.%d,drive=w%d,serial=%s' % (*((2, i) if i < 6 else (3, i - 4)), i, s)] # 6 ports each
for s, _ in keys: c += ['-blockdev', 'driver=file,node-name=f%s,filename=%s/%s.raw' % (s, W, s), '-blockdev', 'driver=raw,node-name=r%s,file=f%s' % (s, s), '-blockdev', 'driver=file,node-name=l%s,filename=%s/%s.log' % (s, W, s), '-blockdev', 'driver=blklogwrites,node-name=w%s,file=r%s,log=l%s,log-sector-size=512' % (s, s, s)]
for s, _ in cuts + keys: open('%s/%s.log' % (W, s), 'wb').close()
for i, s in enumerate(lossy if BLOCKS else {}): c += ['-blockdev', 'driver=nbd,node-name=n%d,server.type=inet,server.host=127.0.0.1,server.port=%d,cache.direct=on' % (i, lossy[s].port), '-device', 'ide-hd,bus=ahci3.%d,drive=n%d,serial=%s,write-cache=on' % (i, i, s)]
q = subprocess.Popen(c); time.sleep(3); assert q.poll() is None
ser = socket.socket(socket.AF_UNIX); ser.connect(W + '/ser'); threading.Thread(target=reader, daemon=True).start()
code = 0
try:
    for i in range(80):
        try: hello.get(timeout=30); break
        except queue.Empty: i % 4 or screen('boot-%02d' % i)
    else: raise SystemExit('Windows did not start')
    time.sleep(10); do('ping')
    if NAME == 'pulls':   # files closed on a key or a fixed disk, and a key that is unplugged while it is written
        for s, l in (('FIX4', 'P'), ('FIX3', 'Q')): scenario('fixed ' + s, fixed, s, l)
        for s, l in (('KEY4', 'K'), ('KEY3', 'L'), ('KEY2', 'M')): scenario('key ' + s, key, s, l)
        scenario('repeated unplugs', rounds, [('RND4', 'R'), ('RND3', 'S'), ('RND2', 'T')], 6)
        for i in range(30):
            for s, m, l in (('BSY2', 'E2', 'W'), ('BSY4', 'E4', 'U'), ('BSY3', 'E3', 'V'))[:1 if i % 6 else 3]:
                if resets < 2 and time.time() - T0 < 3000: disk(s, m, {'BSY4': 7, 'BSY3': 8, 'BSY2': 9}[s]); scenario('unplug %d while writing %s' % (i + 1, s), busy, s, l)
        raise SystemExit('done')
    if NAME == 'swaps': scenario('swaps', swap, 'qdqdqd'); raise SystemExit('end of the short run')
    if NAME in ('aimed', 'aimold'): [scenario('aimed ' + m, aimed, m) for m in ('E4', 'E3')]; raise SystemExit('end of the short run')
    if NAME == 'mapold': scenario('maps', maps); raise SystemExit('end of the short run')
    if NAME == 'tails': scenario('tails', tails); scenario('maps', maps); scenario('mappings and closes', mapclose); [scenario('cut ' + s, keycut, s, l) for (s, _), l in zip(keys, 'KL')]; raise SystemExit('end of the short run')
    if os.path.exists('stall-only'): 
        if NAME == 'before': scenario('swaps', swap, 'iignidgmigndqq'); raise SystemExit('end of the short run')
        for m in ('E4', 'E3'): scenario('names ' + m, names, m)
        scenario('swaps', swap, 'iignidgmigndqq')
        for g in range(20):
            if time.time() - T0 < 3900: scenario('resets %d' % (g + 1), reset, 12)
        raise SystemExit('end of the short run')
    if FAULTS:
        for (s, _), l in zip(cuts, 'ZBXW'): scenario('cut ' + s, cut, s, l)
        rec('faults during the loads', faults())
        for (s, _), l in zip(cuts, 'KLMR'): scenario('recovery by the driver ' + s, replay, 'R' + s, l)
        scenario('memory', memory, 30)
        raise SystemExit('end of the short run')
    if BLOCKS: blocks()
    else:
        for (s, _), l in zip(cuts, 'ZBXW'): scenario('cut ' + s, cut, s, l)
        for (s, _), l in zip(cuts, 'KLMR'): scenario('recovery by the driver ' + s, replay, 'R' + s, l)
        for s, l in (('FIX4', 'P'), ('FIX3', 'Q')): scenario('fixed ' + s, fixed, s, l)
        for s, l in (('KEY4', 'K'), ('KEY3', 'L'), ('KEY2', 'M')): scenario('key ' + s, key, s, l)
        scenario('damaged journal', journal, 'JBAD', 'J')
        scenario('repeated unplugs', rounds, [('RND4', 'R'), ('RND3', 'S'), ('RND2', 'T')], 6)
        for s, l in (('BSY4', 'U'), ('BSY3', 'V'), ('BSY2', 'M')): scenario('unplug while writing ' + s, busy, s, l)
        for s, l in (('DIR4', 'H'), ('DIR3', 'I'), ('DIR2', 'Y')): scenario('folders ' + s, folder, s, l)
        for s, l in (('LOAD4', 'N'), ('LOAD3', 'O')): scenario('load ' + s, load, s, l)
        scenario('pauses', stall, 12)
except (SystemExit, queue.Empty) as e:
    say('END', repr(e)); code = 1
    # ext2 has no journal: e2fsck can have something to repair after an unplug in the middle of a write; on a fixed disk, the last file can be missing
    if str(e) == 'done': code = int(any(re.search('HANG|STOPPED|wrong=[1-9]|stuck threads=[1-9]', str(b)) or 'e2fsck=' in str(b) and 'e2fsck=0' not in str(b) and 'BSY2 1-' not in a or 'photo' in a and 'FIX' not in a and re.search(r'=absent|=wrong', str(b)) for a, b in results))
screen('end')
try: ps('Stop-Computer -Force', 20)
except Exception: pass
try: q.wait(90)
except subprocess.TimeoutExpired: mon('quit'); time.sleep(3); q.kill()
json.dump(results, open(OUT + '/results.json', 'w'), indent=1); print('\n==== RESULTS', NAME); [print(a, ':', b) for a, b in results]; sys.exit(code)
