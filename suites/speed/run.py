#!/usr/bin/env python3
"""run.py NAME : speed of the file systems of one Windows, on emulated disks. For each operation: time measured in Windows,
and the requests which reached the disk (these don't depend on how busy the shared machine is)."""
import base64, json, os, queue, re, socket, statistics, struct, subprocess, sys, threading, time
W, OUT, NAME = '/mnt/w', 'out', sys.argv[1]; OLD = NAME.startswith('v071'); T0 = time.time(); rows = []
def say(*a): print('%7.1f ' % (time.time() - T0) + ' '.join(str(x) for x in a), flush=True)
def sh(c): r = subprocess.run(c, shell=True, capture_output=True, text=True, errors='replace'); assert r.returncode == 0, c + r.stderr; return r.stdout
class Hang(Exception): pass
SIZE = 3 << 30
def disk(serial, fs, sig):
    f = '%s/%s.raw' % (W, serial); b = bytearray(512); b[440:444] = struct.pack('<I', 0x5E580000 + sig); b[446:462] = struct.pack('<B3sB3sII', 0, b'\xfe\xff\xff', 7, b'\xfe\xff\xff', 2048, SIZE // 512 - 2048); b[510:] = b'\x55\xaa'
    with open(f, 'wb') as g: g.write(b); g.truncate(SIZE)
    if fs.startswith('ext'): sh('mkfs.%s -q -F -L %s -E offset=1048576,nodiscard,lazy_itable_init=0 %s %s %d' % (fs, fs, '-O ^metadata_csum_seed,^orphan_file' if fs == 'ext4' else '', f, (SIZE >> 12) - 512))
def mon(cmd):
    s = socket.socket(socket.AF_UNIX); s.settimeout(10); s.connect(W + '/mon'); o = b''
    try:
        while not o.endswith(b'(qemu) '): o += s.recv(4096)
        s.sendall(cmd.encode() + b'\n'); o = b''
        while not o.endswith(b'(qemu) '): o += s.recv(65536)
    except socket.timeout: pass
    s.close(); return o.decode(errors='replace')
def img(tag): mon('screendump %s/s.ppm' % W); time.sleep(1); print('IMG', tag, sh('convert %s/s.ppm -resize 800x -colorspace Gray -quality 35 jpg:- | base64 -w0' % W))
def stats(serial):
    m = re.search(r'^d%s\b.*?rd_bytes=(\d+) wr_bytes=(\d+) rd_operations=(\d+) wr_operations=(\d+) flush_operations=(\d+)' % serial, mon('info blockstats'), re.M); return [int(x) for x in m.groups()]
replies = {}; hello = queue.Queue(); cv = threading.Condition(); num = 0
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
def do(*c, t=600):
    global num; num += 1; n = num; ser.sendall(('%d|' % n + '|'.join(str(x) for x in c) + '\n').encode())
    with cv:
        if not cv.wait_for(lambda: n in replies, t): raise Hang(' '.join(map(str, c)))
        r = replies.pop(n)
    if r.startswith('EXCEPTION'): raise Exception('%s: %s' % (c, r))
    return r
def ps(script, t=180): return do('ps', base64.b64encode(("$ProgressPreference='SilentlyContinue';" + script).encode('utf-16le')).decode(), t=t)
def attach(serial, fs, l):
    o = ps("""$ErrorActionPreference='SilentlyContinue'; $d = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq '%s' }; if (!$d) { 'no disk'; exit }
if ($d.IsOffline) { Set-Disk $d.Number -IsOffline $false }; if ($d.IsReadOnly) { Set-Disk $d.Number -IsReadOnly $false }; Start-Sleep 1
"select disk $($d.Number)", 'select partition 1', 'remove all noerr', 'assign letter=%s' | Set-Content C:\\t\\dp.txt; $o = diskpart /s C:\\t\\dp.txt | Select -Last 2
$p = Get-Partition -DriveLetter %s; if ($p.DiskNumber -ne $d.Number) { "wrong disk: $($p.DiskNumber) instead of $($d.Number) $o"; exit }
if ('%s' -notlike 'ext*') { $o += " " + ($p | Format-Volume -FileSystem %s -Force -Confirm:$false | %% { "$($_.FileSystemType) cluster $($_.AllocationUnitSize)" }) }
"disk=$($d.Number) bus=$($d.BusType) $($o -join ' ')" """ % (serial, l, l, fs, fs if not fs.startswith('ext') else 'NTFS'))
    n = re.search(r'disk=(\d+)', o); say('attach', serial, o)
    if not n: raise Exception('no letter for ' + serial)
    say(do('format', l), '|', do('hotplug', n[1]))
    if do('format', l).lower() != fs and not (fs.startswith('ext') and do('format', l).upper().startswith('EXT')): raise Exception('file system of ' + serial)
def freeletters():
    """Windows gives letters to the removable disks by itself, and one of them could be the letter of another disk."""
    say('letters given by Windows:', ps("""$ErrorActionPreference='SilentlyContinue'; Get-Disk | ? { !$_.IsBoot -and $_.IsOffline } | Set-Disk -IsOffline $false; Start-Sleep 5
$o = Get-Partition | ? { $_.DriveLetter -match '[D-Z]' -and !(Get-Disk $_.DiskNumber).IsBoot } | % { "$($_.DriveLetter)"; Remove-PartitionAccessPath -DiskNumber $_.DiskNumber -PartitionNumber $_.PartitionNumber -AccessPath "$($_.DriveLetter):" }; "[$o]" """))
def remount(l):
    for i in range(8):
        try: return do('dismount', l, t=120)
        except Hang: raise
        except Exception as e: err = e; time.sleep(3)
    say('no dismount', l, err)
def measure(g, fs, s, l, rep, what, *c):
    """The command, then a flush of the volume: the total is the time until everything is on the disk."""
    a = stats(s)
    try: r = [float(x) for x in do(*c).split()]; f = float(do('flush', l))
    except Hang: raise
    except Exception as e: print('FAILED;%s;%s;%s;%s;%s;%s' % (NAME, g, fs, rep, what, e), flush=True); return
    b = stats(s); d = [y - x for x, y in zip(a, b)]
    row = dict(group=g, fs=fs, rep=rep, op=what, ms=r[-1], total=round(r[-1] + f, 1), rdMB=round(d[0] / 1e6, 1), wrMB=round(d[1] / 1e6, 1), rd=d[2], wr=d[3], fl=d[4]); rows.append(row); say('##', json.dumps(row))
def one(g, fs, s, l, rep, mb, n, rn):
    M = lambda what, *c: measure(g, fs, s, l, rep, what, *c); f = l + ':\\big'
    cold = lambda: None if OLD else remount(l)
    M('write big, 1 MiB blocks', 'seqw', f, mb, 1024, 0); cold()
    M('read big, 1 MiB blocks' + (', cached' if OLD else ''), 'seqr', f, mb, 1024, 0); cold()
    M('read big, 1 MiB blocks, no cache', 'seqr', f, mb, 1024, 1)
    if not OLD: cold(); M('read big, 4 KiB blocks', 'seqr', f, mb, 4, 0); cold()
    M('read 4 KiB at random, no cache', 'rndr', f, mb, rn, 1); M('write 4 KiB at random, no cache', 'rndw', f, mb, rn, 1); M('write 4 KiB at random', 'rndw', f, mb, rn, 0)
    M('overwrite big, 1 MiB blocks', 'seqw', f, mb, 1024, 0); do('del', f)
    M('write big, 4 KiB blocks', 'seqw', f, mb // 2, 4, 0); do('del', f); M('write big, 1 MiB blocks, no cache', 'seqw', f, mb, 1024, 1); do('del', f); do('flush', l)
    M('create small files', 'small', 'create', l + ':\\small', n, 4096); cold(); M('read small files' + (', cached' if OLD else ''), 'small', 'read', l + ':\\small', n, 4096); M('delete small files', 'small', 'delete', l + ':\\small', n, 4096)
def kept(g, fs, s, l, what, mb, kb, count):
    """What reaches the disk while the file stays opened after the writes."""
    do('del', l + ':\\open'); do('flush', l); a = stats(s); t = time.time(); r = do('keep', l + ':\\open', mb, kb, count); out = []
    for at in (0, 0.5, 1.5, 3, 6, 12): time.sleep(max(0, t + at - time.time())); b = stats(s); out.append('%.1f s: %.2f MB %d writes %d flushes' % (time.time() - t, (b[1] - a[1]) / 1e6, b[3] - a[3], b[4] - a[4]))
    b = stats(s); r2 = do('closekept'); e = stats(s); print('KEPT;%s;%s;%s;%s; written in %s ms; %s; close: %.2f MB %d writes %d flushes' % (NAME, g, fs, what, r, '; '.join(out), (e[1] - b[1]) / 1e6, e[3] - b[3], e[4] - b[4]), flush=True)
def pulled(g, fs, s, l):
    """The key is unplugged two seconds after the last write, with the files still opened: what is on it ?"""
    do('keep', l + ':\\large', 0, 1024, 16); do('keep', l + ':\\tiny', 0, 0, 3); time.sleep(2); mon('device_del u' + s); time.sleep(1)
    sh('dd if=%s/%s.raw of=%s/p bs=1M skip=1 conv=sparse status=none' % (W, s, W)); f = subprocess.run(['e2fsck', '-fn', W + '/p'], capture_output=True, text=True); res = []
    for n, size in (('large', 16 << 20), ('tiny', 3000)):
        if os.path.exists(W + '/x'): os.remove(W + '/x')
        subprocess.run(['debugfs', '-R', 'dump /%s %s/x' % (n, W), W + '/p'], capture_output=True); b = open(W + '/x', 'rb').read() if os.path.exists(W + '/x') else b''
        # same data as in agent.cs: byte i of a block is (i * 31 + i / 256 + 1) & 255
        unit = 1 << 20 if n == 'large' else 1000; ref = bytes((i * 31 + (i >> 8) + 1) & 255 for i in range(unit)); good = sum(b[i * unit:(i + 1) * unit] == ref for i in range(size // unit)); res.append('%s: %d bytes of %d, %d good blocks of %d' % (n, len(b), size, good, size // unit))
    print('PULLED;%s;%s;%s; e2fsck %d' % (NAME, fs, '; '.join(res), f.returncode), flush=True)
FS = ['ntfs', 'exfat', 'ext4', 'ext3', 'ext2']
# group, file systems, options of the disk, MiB of the big file, small files, random transfers, rounds
GROUPS = [('sata', FS, '', 512, 1000, 3000, 3), ('usb', FS, '', 512, 1000, 3000, 3), ('slow', FS[:3], ',throttling.iops-total=300,throttling.bps-total=120000000', 256, 300, 600, 2)]
vols = []; letters = iter('GHIJKLMNOPQRS'); k = 0; ahci = 0
c = ['qemu-system-x86_64', '-enable-kvm', '-machine', 'pc', '-cpu', 'host,pmu=off,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_time', '-smp', '4', '-m', '6G', '-drive', 'if=ide,index=0,format=raw,file=%s/win.raw,cache=unsafe' % W, '-device', 'qemu-xhci,id=xhci,p2=8,p3=8', '-global', 'scsi-hd.dpofua=on',
     '-nic', 'none', '-vga', 'std', '-display', 'none', '-chardev', 'socket,id=ser,path=%s/ser,server=on,wait=off' % W, '-serial', 'chardev:ser', '-monitor', 'unix:%s/mon,server,nowait' % W, '-rtc', 'base=localtime']
for g, fss, opt, *a in GROUPS:
    if g != 'usb': c += ['-device', 'ich9-ahci,id=ahci-%s' % g]
    for i, fs in enumerate(fss):
        k += 1; s = (g + fs).upper(); disk(s, fs, k); vols.append((g, fs, s, next(letters))); c += ['-drive', 'if=none,id=d%s,format=raw,file=%s/%s.raw,cache=writeback%s' % (s, W, s, opt)]
        c += ['-device', 'usb-storage,id=u%s,bus=xhci.0,drive=d%s,serial=%s,removable=on' % (s, s, s) if g == 'usb' else 'ide-hd,bus=ahci-%s.%d,drive=d%s,serial=%s' % (g, i, s, s)]
q = subprocess.Popen(c); time.sleep(3); assert q.poll() is None
ser = socket.socket(socket.AF_UNIX); ser.connect(W + '/ser'); threading.Thread(target=reader, daemon=True).start(); code = 0
try:
    for i in range(60):
        try: hello.get(timeout=30); break
        except queue.Empty: i % 6 or img('boot-%02d' % i)
    else: raise SystemExit('Windows did not start')
    time.sleep(60); do('ping')
    say(ps("""Set-MpPreference -DisableRealtimeMonitoring $true -EA SilentlyContinue; Add-MpPreference -ExclusionPath (71..83 | % { "$([char]$_):\\" }) -EA SilentlyContinue; Stop-Service SysMain,WSearch -Force -EA SilentlyContinue
"real time protection: $((Get-MpComputerStatus).RealTimeProtectionEnabled), $((Get-Item C:\\Windows\\System32\\drivers\\ntfs.sys).VersionInfo.ProductVersion)" """))
    dead = set()
    def guard(s, f, *a):
        if s in dead: return
        try: f(*a)
        except Hang as e: say('HANG', s, e); dead.add(s); img('hang-' + s)
        except Exception as e:
            say('ERROR', s, type(e).__name__, e)
            if f is attach: dead.add(s)
    freeletters()
    for g, fs, s, l in vols: guard(s, attach, s, fs, l)
    for g, fss, opt, mb, n, rn, rounds in GROUPS:
        for rep in range(rounds):
            for v in vols:
                if v[0] == g: guard(v[2], one, *v, rep, mb, n, rn)
    for g, fs, s, l in vols:
        if g != 'slow': guard(s, kept, g, fs, s, l, '16 MB, 1 MiB blocks', 0, 1024, 16); guard(s, kept, g, fs, s, l, '4 MB, 4 KiB blocks', 0, 4, 1024); guard(s, kept, g, fs, s, l, '3 blocks of 1000 bytes', 0, 0, 3)
    if OLD:   # locking a volume can block this version: only at the end
        for g, fs, s, l in vols:
            def last():
                mb = 256; f = l + ':\\big'; do('seqw', f, mb, 1024, 0); do('small', 'create', l + ':\\small', 300, 4096)
                for what, *x in (('read big, 1 MiB blocks', 'seqr', f, mb, 1024, 0), ('read small files', 'small', 'read', l + ':\\small', 300, 4096)): remount(l); measure(g + ' end', fs, s, l, 0, what, *x)
            guard(s, last)
    for g, fs, s, l in vols:
        if g == 'usb' and fs.startswith('ext'): guard(s, pulled, g, fs, s, l)
except (SystemExit, Hang) as e: say('END', repr(e)); code = 1; img('end')
try: ps('Stop-Computer -Force', 30)
except Exception: pass
try: q.wait(120)
except subprocess.TimeoutExpired: mon('quit'); time.sleep(3); q.kill(); say('Windows did not stop')
for g, fs, s, l in vols:
    if fs.startswith('ext'): r = subprocess.run('dd if=%s/%s.raw of=%s/p bs=1M skip=1 conv=sparse status=none; e2fsck -fn %s/p' % (W, s, W, W), shell=True, capture_output=True, text=True); say('e2fsck', s, r.returncode, r.stdout[-300:].replace('\n', ' ') if r.returncode else '')
json.dump(rows, open(OUT + '/results.json', 'w'))
print('\n==== RESULTS %s : median [min-max] ms, total with the flush of the volume | MB read, written | requests read, write, flush' % NAME)
for g in dict.fromkeys(r['group'] for r in rows):
    for op in dict.fromkeys(r['op'] for r in rows if r['group'] == g):
        for fs in FS:
            x = [r for r in rows if (r['group'], r['op'], r['fs']) == (g, op, fs)]
            if not x: continue
            m = lambda key: statistics.median(r[key] for r in x); t = [r['total'] for r in x]
            print('RES;%s;%s;%s;%s;%.0f;%.0f;%.0f;%.0f;%.1f;%.1f;%d;%d;%d' % (NAME, g, op, fs, m('ms'), m('total'), min(t), max(t), m('rdMB'), m('wrMB'), m('rd'), m('wr'), m('fl')))
sys.exit(code)
