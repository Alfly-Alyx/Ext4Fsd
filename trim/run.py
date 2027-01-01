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
    b = bytearray(lzma.open('disks/%s.raw.xz' % model).read()); b[440:444] = struct.pack('<I', 0x5E570000 + sig)
    f = '%s/%s.raw' % (W, serial); open(f, 'wb').write(b)
    if model != 'JB':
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
def plug(serial, letter, uas=False):
    global nplug; nplug += 1; k = 'u%d' % nplug
    mon('drive_add 0 if=none,id=d%s,format=raw,file=%s/%s.raw,cache=writeback,discard=unmap' % (k, W, serial))
    if uas: mon('device_add usb-uas,bus=xhci.0,id=%s,attached=off' % k); mon('device_add scsi-hd,bus=%s.0,id=h%s,drive=d%s,serial=%s,rotation_rate=1' % (k, k, k, serial)); mon('qom-set /machine/peripheral/%s attached true' % k)
    else: mon('device_add usb-storage,bus=xhci.0,id=%s,drive=d%s,serial=%s,removable=on' % (k, k, serial))
    plugged.add(k)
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
    try: f(*a); rec(name, 'finished'); hold(name)
    except Hang as e: rec(name, 'HANG ' + str(e)); recover(re.sub(r'\W+', '-', name))
    except Exception as e: rec(name, 'STOPPED %s: %s' % (type(e).__name__, e))
def hold(name):
    o = ps("$k = Get-Item HKLM:\\SYSTEM\\CurrentControlSet\\Services\\Ext2Fsd\\Hold; ($k.GetValueNames() | sort | % { $_ + '=' + $k.GetValue($_) }) -join '; '")
    if o: rec('hold after ' + name, o)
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
def fill(l, tag):
    """Files side by side, then every other one is deleted: a wrong TRIM would damage the ones that stay."""
    for i in range(1, 41): do('write', '%s:\\v\\%s%d' % (l, tag, i), 500 + i, 1500 * i + 4096 * (i % 5), 'close', quiet=True)
    do('flush', l, quiet=True)
    ps(''.join("[IO.File]::Delete('%s:\\v\\%s%d');" % (l, tag, i) for i in range(1, 41, 2)))
    return [('v/%s%d' % (tag, i), 500 + i, 1500 * i + 4096 * (i % 5)) for i in range(2, 41, 2)]
def cut(serial, l):
    """Files are flushed one by one, then deletions and a load. cuts.py examines the log of the disk writes later."""
    attach(serial, l); do('mkdir', l + ':\\d'); do('mkdir', l + ':\\v')
    for i in range(1, 13): do('write', l + ':\\d\\k%d' % i, 200 + i, 3777 * i, 'keep', quiet=True); mark(serial, 'd/k%d' % i, 200 + i, 3777 * i)
    kept = fill(l, 'a'); do('flush', l, quiet=True)
    for f in kept: mark(serial, *f)
    do('write', l + ':\\big', 77, 6000000, 'close'); do('flush', l); a = trimmed(serial); ps("[IO.File]::Delete('%s:\\big')" % l); time.sleep(12); do('flush', l); time.sleep(6)
    rec('TRIM after deleting 6 MB on ' + serial, '%d bytes' % (trimmed(serial) - a))
    kept += fill(l, 'b'); do('flush', l, quiet=True); rec('small files ' + serial, do('small', l + ':\\small', 200, t=300))
    rec('whole free space ' + serial, do('trim', l, 0, 1000)); photo(serial, 'after-trim', kept)
    n = start('load', l + ':', 60, 6, 1); m = start('trim', l, 50, 1 << 40); rec('load ' + serial, wait(n, 200, 'load')); rec('trims during the load ' + serial, wait(m, 60, 'trim')); do('flush', l)
    rec('kept files read by Windows ' + serial, ' '.join(sorted({do('read', l + ':\\' + p.replace('/', '\\'), s, n, quiet=True) for p, s, n in kept})))
    rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'dismounted', kept); rec('TRIM total ' + serial, '%d bytes' % trimmed(serial))
def trimmed(serial):
    """Bytes that were trimmed, from the log of QEMU."""
    t = 0
    with open('%s/%s.log' % (W, serial), 'rb') as g:
        size = os.fstat(g.fileno()).st_size; h = g.read(28)
        if len(h) < 28: return 0
        ss = struct.unpack('<QQQL', h)[3]; p = ss
        while p + 32 <= size:
            g.seek(p); sec, ns, fl, dl = struct.unpack('<QQQQ', g.read(32)); p += ss
            if fl & 4: t += ns * ss
            else: p += ns * ss
    return t
def off(serial, l):
    """The setting of Windows that disables TRIM, changed while the volume is mounted."""
    attach(serial, l)
    for v in (1, 0, 1):
        ps("fsutil behavior set DisableDeleteNotify %d" % v); time.sleep(7); do('write', l + ':\\big', 77, 6000000, 'close'); do('flush', l); a = trimmed(serial); ps("[IO.File]::Delete('%s:\\big')" % l); time.sleep(12); do('flush', l)
        rec('TRIM with DisableDeleteNotify=%d on %s' % (v, serial), '%d bytes' % (trimmed(serial) - a))
        try: x = do('trim', l, 0, 1000)
        except Exception as e: x = str(e)
        rec('whole free space with DisableDeleteNotify=%d' % v, x)
    rec('dismount ' + serial, do('dismount', l, t=120)); photo(serial, 'dismounted'); ps("fsutil behavior set DisableDeleteNotify 0")
def damaged(serial, l):
    attach(serial, l); rec('whole free space of a damaged volume ' + serial, do('trim', l, 0, 1000)); rec('dismount ' + serial, do('dismount', l, t=90))
def uas(serial, l):
    """Unplugs of a UAS key that supports UNMAP, just after and during deletions."""
    kept = []
    for i in range(1, 7):
        k = plug(serial, l, True); old = {do('read', l + ':\\' + p.replace('/', '\\'), s, n, quiet=True) for p, s, n in kept}
        if i == 1: do('mkdir', l + ':\\v'); rec('device sees TRIM', ps("(fsutil behavior query DisableDeleteNotify) -join ' '"))
        kept += fill(l, 'r%d_' % i); 
        if i % 2 == 0: n = start('load', l + ':', 10, 4, 0); time.sleep(5)
        a = os.stat('%s/%s.raw' % (W, serial)).st_blocks * 512; pull(k); photo(serial, 'round%d' % i, kept); rec('round %d %s' % (i, serial), 'read back: %s, allocated on the host: %d' % (sorted(old), a))
        if i % 2 == 0: rec('load ' + serial, wait(n, 150, 'load during the unplug'))
        wait_gone(l)
def mark(serial, path, seed, n):
    with open('%s/%s.log' % (W, serial), 'rb') as f: h = struct.unpack('<QQQL', f.read(28))
    marks.setdefault(serial, []).append((h[2], path, seed, n)); json.dump(marks, open(W + '/marks.json', 'w'))
def replay(serial, l):
    """A copy taken during a load is recovered by the driver itself."""
    photo(serial, 'before-recovery'); k = plug(serial, l); rec('write after recovery ' + serial, do('write', l + ':\\after', 9, 5000, 'close')); rec('dismount ' + serial, do('dismount', l, t=90)); photo(serial, 'after-recovery', [('after', 9, 5000)] + [(p, s, n) for _, p, s, n in marks.get(serial[1:], [])]); pull(k)
def diskpart(*c): return ps("%s | Set-Content C:\\t\\v.txt; (diskpart /s C:\\t\\v.txt | Select -Skip 6) -join ' '" % ', '.join("'%s'" % x for x in c), 300)
def vhdx(name, mb, l):
    """How many blocks of 32 MB of a VHDX file are still in use after the space of deleted files was trimmed ? NTFS is the reference.
    The file itself only gets smaller later, so the table of its blocks is read."""
    f = 'C:\\v\\%s.vhdx' % name; ps("mkdir C:\\v -Force"); say(diskpart('create vdisk file=%s maximum=%d type=expandable' % (f, mb + 2)))
    size = lambda: int(ps("(Get-Item %s).Length" % f)) >> 20
    def attach():
        say(diskpart('select vdisk file=' + f, 'attach vdisk')); time.sleep(3); d = ps("(Get-Disk | ? { $_.Location -eq '%s' }).Number" % f)
        say(diskpart('select disk ' + d, 'attributes disk clear readonly noerr')); return d
    def detach(): say(diskpart('select vdisk file=' + f, 'detach vdisk')); time.sleep(3); return do('bat', f, (mb + 2 + 31) // 32)
    d = attach()
    if name != 'ntfs': say('image', do('image', d, 'C:\\t\\%s.bin' % name, t=300))
    else: say(diskpart('select disk ' + d, 'online disk noerr', 'attributes disk clear readonly noerr', 'create partition primary'))
    say('empty', detach())
    def on(first):
        d = attach(); say(diskpart('select disk ' + d, 'online disk noerr')); x = ''
        for i in range(8):
            time.sleep(4); o = diskpart('rescan', 'select disk ' + d, 'select partition 1', 'assign letter=' + l); x = do('format', l)
            if first and name == 'ntfs' and 'Could not find' not in x: say('format', ps('Format-Volume -DriveLetter %s -FileSystem NTFS -Force | Out-String' % l, 200)); x = do('format', l)
            if 'EXC' not in x: return
            say(o)
        raise Exception('no file system: %s / %s' % (x, ps("Get-Disk %s | fl | Out-String; Get-Partition -DiskNumber %s | fl | Out-String; Get-Volume | Out-String" % (d, d))))
    res = []
    for i, way in enumerate(('no TRIM', 'deletion', 'whole free space')):
        ps("fsutil behavior set DisableDeleteNotify %d" % (way != 'deletion')); on(i == 0); time.sleep(7); do('mkdir', l + ':\\f'); n = int(mb * .6 / 6)
        for j in range(n):
            x = do('write', l + ':\\f\\%d' % j, j, 6000000, 'close', quiet=True)
            if x != 'ok': raise Exception(x)
        do('flush', l, quiet=True); ps("Remove-Item %s:\\f\\*" % l); time.sleep(12); do('flush', l); time.sleep(3)
        if way == 'whole free space':
            ps("fsutil behavior set DisableDeleteNotify 0"); time.sleep(7)
            say('TRIM', ps("Optimize-Volume -DriveLetter %s -ReTrim -Verbose 4>&1 | Out-String" % l, 200) if name == 'ntfs' else do('trim', l, 0, 1 << 40))
        say('dismount', do('dismount', l, t=90)); x = detach(); rec('VHDX %s, %s' % (name, way), '%s, file %d MB' % (x, size()))
    ps("fsutil behavior set DisableDeleteNotify 0")
marks = {}
def journal(serial, l): attach(serial, l); rec('write with a damaged journal', do('write', l + ':\\forbidden', 5, 5000, 'close')); rec('dismount ' + serial, do('dismount', l, t=90)); photo(serial, 'after')

usb = [('SAS4', 'E4'), ('SAS2', 'E2')]
sata = [('LOAD4', 'E4'), ('ERR4', 'E4'), ('CNT4', 'E4')]
cuts = [('CUT4', 'E4'), ('CUT3', 'E3'), ('CUTC', 'E4'), ('CUTK', 'E4'), ('CUT2', 'E2'), ('CUTN', 'E4'), ('OFF4', 'E4')]
mkfs = {'CUTC': ['-b', '4096', '-O', 'metadata_csum,64bit'], 'CUTK': ['-b', '1024', '-O', 'metadata_csum'], 'CUTN': ['-b', '4096', '-O', '^has_journal,^orphan_file,^metadata_csum_seed']}
for i, (s, m) in enumerate(usb + sata + cuts): disk(s, m, i + 1)
def dbg(s, *c):
    x = subprocess.run(['debugfs', '-w', '%s/%s.raw?offset=1048576' % (W, s)], input='\n'.join(c) + '\n', capture_output=True, text=True); say(s, x.stdout, x.stderr)
dbg('ERR4', 'ssv state 3', 'show_super_stats -h'); dbg('CNT4', 'set_bg 0 free_blocks_count 5', 'set_bg 0 checksum calc')
for s, o in mkfs.items():
    p = W + '/new'; open(p, 'wb').truncate(48 << 20); x = sh('mkfs.ext4', '-q', '-F', *o, p); assert x.returncode == 0, x.stderr
    os.makedirs(W + '/mp', exist_ok=True); x = sh('mount', '-o', 'loop', p, W + '/mp'); assert x.returncode == 0, x.stderr; os.mkdir(W + '/mp/linux'); sh('umount', W + '/mp')
    say(s, sh('dumpe2fs', '-h', p).stdout.replace('\n', '; ')); 
    with open('%s/%s.raw' % (W, s), 'r+b') as g: g.seek(1 << 20); g.write(open(p, 'rb').read())
for s, _ in cuts: shutil.copy('%s/%s.raw' % (W, s), '%s/%s.start' % (W, s))
c = ['qemu-system-x86_64', '-enable-kvm', '-machine', 'pc', '-cpu', 'host', '-smp', '4', '-m', '6G', '-drive', 'if=ide,index=0,format=raw,file=%s/win.raw,cache=unsafe' % W, '-device', 'ich9-ahci,id=ahci', '-device', 'qemu-xhci,id=xhci',
     '-nic', 'none', '-vga', 'std', '-display', 'none', '-chardev', 'socket,id=ser,path=%s/ser,server=on,wait=off,logfile=%s/serial.log' % (W, OUT), '-serial', 'chardev:ser', '-monitor', 'unix:%s/mon,server,nowait' % W, '-rtc', 'base=localtime']
if os.path.exists(W + '/v.fd'): c += ['-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd', '-drive', 'if=pflash,format=raw,file=%s/v.fd' % W]
for i, (s, m) in enumerate(sata): c += ['-drive', 'if=none,id=s%d,format=raw,file=%s/%s.raw,cache=writeback,discard=unmap' % (i, W, s), '-device', 'ide-hd,bus=ahci.%d,drive=s%d,serial=%s,rotation_rate=1' % (i, i, s)]
c += ['-device', 'ich9-ahci,id=ahci2', '-device', 'ich9-ahci,id=ahci3']
for i, (s, m) in enumerate(cuts): c += ['-blockdev', 'driver=file,node-name=f%d,discard=unmap,filename=%s/%s.raw' % (i, W, s), '-blockdev', 'driver=raw,node-name=r%d,discard=unmap,file=f%d' % (i, i), '-blockdev', 'driver=file,node-name=l%d,filename=%s/%s.log' % (i, W, s),
      '-blockdev', 'driver=blklogwrites,node-name=w%d,file=r%d,log=l%d,discard=unmap,log-sector-size=512' % (i, i, i), '-device', 'ide-hd,bus=ahci%d.%d,drive=w%d,serial=%s,rotation_rate=1' % (2 + i // 6, i % 6, i, s)]
for s, _ in cuts: open('%s/%s.log' % (W, s), 'wb').close()
q = subprocess.Popen(c); time.sleep(3); assert q.poll() is None
ser = socket.socket(socket.AF_UNIX); ser.connect(W + '/ser'); threading.Thread(target=reader, daemon=True).start()
code = 0
try:
    for i in range(80):
        try: hello.get(timeout=30); break
        except queue.Empty: i % 4 or screen('boot-%02d' % i)
    else: raise SystemExit('Windows did not start')
    time.sleep(10); do('ping')
    say('trim', ps("Get-PhysicalDisk | % { $_.SerialNumber + ' ' + $_.MediaType }; fsutil behavior query DisableDeleteNotify"))
    taken = ps("([IO.DriveInfo]::GetDrives() | % { $_.Name[0] }) -join ''"); say('letters in use', taken, '; online disks', ps("(Get-Disk | ? { !$_.IsOffline } | % { $_.SerialNumber }) -join ' '"))
    free = [x for x in 'KLMRSTOPQXYZ' if x not in taken]
    if NAME.startswith('vhdx'):
        for (v, mb), l in zip((('ntfs', 1000), ('v4', 1000), ('v3', 1000), ('v1', 480)), free): scenario('vhdx ' + v, vhdx, v, mb, l)
    else:
        for (s, _), l in zip(cuts[:-1], free): scenario('cut ' + s, cut, s, l)
        scenario('disabled OFF4', off, 'OFF4', 'U')
        # unplug not tested: Windows doesn't see the SAS and UAS disks of QEMU, and a usual USB key has no TRIM
        scenario('damaged ERR4', damaged, 'ERR4', 'I'); scenario('damaged CNT4', damaged, 'CNT4', 'J')
        scenario('load LOAD4', load, 'LOAD4', 'N')
except (SystemExit, queue.Empty) as e: say('END', repr(e)); code = 1
screen('end')
try: hold('all')
except Exception as e: say('hold', repr(e))
try: ps('Stop-Computer -Force', 20)
except Exception: pass
try: q.wait(90)
except subprocess.TimeoutExpired: mon('quit'); time.sleep(3); q.kill()
json.dump(results, open(OUT + '/results.json', 'w'), indent=1); print('\n==== RESULTS', NAME); [print(a, ':', b) for a, b in results]; sys.exit(code)
