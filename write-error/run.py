#!/usr/bin/env python3
"""run.py NAME : tests one build of the driver in the VM, with real unplugs of an emulated USB key."""
import base64, hashlib, json, lzma, os, queue, re, shutil, socket, struct, subprocess, sys, threading, time
W, OUT, NAME = '/mnt/w', 'out', sys.argv[1]
VAR = sys.argv[2] if len(sys.argv) > 2 else ''
T0 = time.time(); results = []; resets = 0

def say(*a):
    l = '%7.1f ' % (time.time() - T0) + ' '.join(str(x) for x in a); print(l, flush=True); open(OUT + '/log.txt', 'a').write(l + '\n')
def sh(*c): return subprocess.run(c, capture_output=True, text=True, errors='replace')
class Hang(Exception): pass

# ---- disks: MBR, one partition at 1 MiB, some sectors refuse to be written
import numpy as np
MB = 1 << 20; SIZE = 256; FILE = 15 * MB
def data(seed, n): i = np.arange(n, dtype=np.int64); d = ((i * 31 + seed * 7 + (i >> 8) * 13 + (i >> 16)) & 255).astype(np.uint8).tobytes(); return d if seed < 1000 else bytes(n // 2) + d[n // 2:]  # the first half is a hole
def disk(serial, kind, zones, sig):
    f = '%s/%s.raw' % (W, serial); p = W + '/fs'; typ = 7  # diskpart gives no letter to 0x83
    if os.path.exists(p): os.remove(p)
    with open(p, 'wb') as g: g.truncate(SIZE * MB)
    c = ['mkntfs', '-F', '-Q', '-q', '-p', '2048', '-H', '255', '-S', '63', p] if kind == 'ntfs' else ['mke2fs', '-q', '-F', '-t', 'ext4', '-b', '4096', '-O', '^metadata_csum_seed,^orphan_file' + (',^has_journal' if kind == 'ext4-nojournal' else ',^extent,^64bit,^metadata_csum' if kind == 'ext3' else ''), p]
    r = sh(*c); assert r.returncode == 0, r.stderr
    b = bytearray(512); b[440:444] = struct.pack('<I', 0x5E580000 + sig); b[446:462] = struct.pack('<B3sB3sII', 0, b'\x20\x21\x00', typ, b'\xfe\xff\xff', 2048, SIZE * 2048); b[510:] = b'\x55\xaa'
    with open(f, 'wb') as g: g.write(b); g.seek(MB); g.write(open(p, 'rb').read()); g.truncate((SIZE + 4) * MB)
    if zones == 'meta': zones = [(16384 + 64 * 1024, 65536)] if kind == 'ntfs' else [(4096 * inode_block(p), 4096)]
    with open('%s/%s.conf' % (W, serial), 'w') as g:
        for off, n in zones:
            for q in range((MB + off) // 512, (MB + off + n) // 512, 8): g.write('[inject-error]\nevent = "none"\niotype = "write"\nerrno = "5"\nsector = "%d"\nonce = "off"\n\n' % q)
    if VAR == 'dm': dm(serial, f, zones)
    say('disk', serial, kind, 'refused zones (KiB in the partition):', ' '.join('%d+%d' % (a // 1024, n // 1024) for a, n in zones))
TABLE = {}
def dm(serial, f, zones):
    """The kernel of the host refuses the writes, once arm() was called: Windows mounts some disks at the first start already."""
    lo = sh('losetup', '-f', '--show', f).stdout.strip(); t = []; pos = 0; size = os.path.getsize(f) // 512
    for off, n in zones:
        a = (MB + off) // 512; t += ['%d %d linear %s %d' % (pos, a - pos, lo, pos), '%d %d flakey %s %d 0 1 1 error_writes' % (a, n // 512, lo, a)]; pos = a + n // 512
    t.append('%d %d linear %s %d' % (pos, size - pos, lo, pos)); TABLE[serial] = ('0 %d linear %s 0\n' % (size, lo), '\n'.join(t) + '\n')
    r = subprocess.run(['dmsetup', 'create', serial], input=TABLE[serial][0], capture_output=True, text=True); assert r.returncode == 0, r.stderr
def arm(serial, on=1):
    for c in (['suspend', '--noflush', '--nolockfs', serial], ['load', serial], ['resume', serial]):
        r = subprocess.run(['dmsetup'] + c, input=TABLE[serial][on] if c[0] == 'load' else '', capture_output=True, text=True); assert r.returncode == 0, r.stderr
    say('refuse' if on else 'accept', serial)
def inode_block(p): return int(re.search(r'located at block (\d+)', sh('debugfs', '-R', 'imap <12>', p).stdout)[1])
DATA = [(m * MB, 65536) for m in range(46, 250, 8) if not 124 <= m <= 132]
def check(serial, kind, files):
    """What is really on the disk, read by Linux after the volume was dismounted."""
    p = W + '/fs'
    with open('%s/%s.raw' % (W, serial), 'rb') as a, open(p, 'wb') as b: a.seek(MB); b.write(a.read(SIZE * MB))
    res = []; r = sh('ntfsfix', '-n', p) if kind == 'ntfs' else sh('e2fsck', '-fn', p); res.append('%s=%d' % ('ntfsfix' if kind == 'ntfs' else 'e2fsck', r.returncode))
    for path, seed, n in files:
        x = W + '/x'; open(x, 'wb').close()
        if kind == 'ntfs': subprocess.run(['ntfscat', p, path], stdout=open(x, 'wb'), stderr=subprocess.DEVNULL)
        else: sh('debugfs', '-R', 'dump /%s %s' % (path, x), p)
        got = np.fromfile(x, np.uint8); want = np.frombuffer(data(seed, n), np.uint8)
        if len(got) != n: res.append('%s:%s' % (path, 'absent' if not len(got) else 'size %d instead of %d' % (len(got), n))); continue
        k = np.unique(np.nonzero(got != want)[0] // 4096); res.append('%s:%s' % (path, 'intact' if not len(k) else 'DAMAGED %d KiB' % (4 * len(k))))
    rec('on the disk %s' % serial, ', '.join(res))
def rec(what, value): say('##', what, ':', value); results.append((what, value))

# ---- virtual machine
def mon(cmd):
    s = socket.socket(socket.AF_UNIX); s.settimeout(10); s.connect(W + '/mon'); o = b''
    try:
        while not o.endswith(b'(qemu) '):
            x = s.recv(4096); o += x
            if not x: break
        s.sendall(cmd.encode() + b'\n'); o = b''
        while not o.endswith(b'(qemu) '):
            x = s.recv(4096); o += x
            if not x: break # after quit
    except (socket.timeout, OSError): pass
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
"disk=$($d.Number) bus=$($d.BusType) $($o -join ' ')" """ % (serial, letter, letter, letter), 400)
    say('attach', serial, o); m = re.search(r'disk=(\d+)', o)
    if not m: raise Exception('attach %s: %s' % (serial, o))
    f = do('format', letter, t=60)
    if not f.upper().startswith(('EXT', 'NTFS')): raise Exception('attach %s: file system %s' % (serial, f))
    return m[1]
def scenario(name, f, *a):
    say('=====', name)
    try: f(*a); rec(name, 'finished')
    except Hang as e: rec(name, 'HANG ' + str(e)); recover(re.sub(r'\W+', '-', name))
    except Exception as e: rec(name, 'STOPPED %s: %s' % (type(e).__name__, e))
def events(tag):
    """Everything Windows told since the last call: event log (26 = message on the screen), and what is on the screen now."""
    o = ps("""$f = 'C:\\t\\since.txt'; $t = if (Test-Path $f) { [datetime](Get-Content $f) } else { (Get-Date).AddMinutes(-2) }; (Get-Date).ToString('o') | Set-Content $f
Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = $t } -EA SilentlyContinue | ? { $_.Level -le 3 -or $_.Id -in 26, 50, 98, 140, 141 } | ? { $_.ProviderName -notmatch 'DistributedCOM|Service Control|Time-Service|DNS|Dhcp|Kernel-Boot' } | Group { "$($_.ProviderName) $($_.Id): " + ("$($_.Message)" -replace '\\s+', ' ' -replace '(LBA|address|block) 0x\\w+', '$1 ..') } | % { "[$($_.Count)x $($_.Name)]" }""", 120)
    rec('events ' + tag, o or 'NONE'); screen(re.sub(r'\W+', '-', tag))
def state(l): rec('dirty ' + l, ps('fsutil dirty query %s: ; "mounted: " + (Test-Path %s:\\)' % (l, l)))
def end(serial, l, kind, files): state(l); rec('dismount ' + serial, do('dismount', l, t=900)); time.sleep(2); events(serial + ' end'); check(serial, kind, files)
def copies(serial, l, kind):
    attach(serial, l); events(serial + ' before'); arm(serial); rec('copy ' + serial, do('copy', l, 13, FILE, t=900)); time.sleep(45); events(serial + ' after the copies'); a = io(serial); time.sleep(120); b = io(serial); rec('disk %s, idle for two minutes' % serial, '%d writes, %d KiB, busy %d ms' % (b[4] - a[4], (b[6] - a[6]) // 2, b[9] - a[9])); events(serial + ' two minutes later'); end(serial, l, kind, [('c%d' % i, i, FILE) for i in range(1, 14)])
def io(serial): return [int(x) for x in open('/sys/block/%s/stat' % os.path.basename(os.path.realpath('/dev/mapper/' + serial))).read().split()]
def protect(serial, l, kind):
    """The disk becomes read-only for Windows while copied data is still in the cache."""
    n = attach(serial, l); events(serial + ' before'); rec('copy ' + serial, do('copy', l, 13, FILE, t=900)); rec('read-only ' + serial, ps('Set-Disk %s -IsReadOnly $true; (Get-Disk %s).IsReadOnly' % (n, n), 200))
    time.sleep(60); events(serial + ' read-only'); end(serial, l, kind, [('c%d' % i, i, FILE) for i in range(1, 14)])
LOAD = r'''$i = 0; while (!(Test-Path C:\t\stop)) { $i++; $d = "%s:\d$i"; try { [IO.Directory]::CreateDirectory("$d\sub") | Out-Null; foreach ($k in 1..6) { [IO.File]::WriteAllBytes("$d\f$k", (New-Object byte[] (3000 * $k))) }
[IO.File]::Move("$d\f1", "$d\sub\moved"); [IO.File]::Delete("$d\f2"); if ($i -gt 40) { [IO.Directory]::Delete("%s:\d$($i - 40)", $true) } } catch { $_.Exception.Message | Add-Content C:\t\load.err }; Start-Sleep -Milliseconds 15 }; $i | Set-Content C:\t\load.n'''
def refuse(serial, l, kind):
    """All the writes are refused for a while, accepted again, and the disk is unplugged at once: what is on it then?
    Every second round refuses nothing, to compare."""
    import random; rnd = random.Random(5); raw = '%s/%s.raw' % (W, serial); start = open(raw, 'rb').read(); tot = {0: [0, 0], 1: [0, 0]}
    for i in range(60):
        on = i % 2; n = attach(serial, l)
        ps("Remove-Item C:\\t\\stop, C:\\t\\load.err, C:\\t\\load.n -EA SilentlyContinue; '%s' | Set-Content C:\\t\\load.ps1; Start-Process powershell -WindowStyle Hidden -ArgumentList '-NoProfile -ExecutionPolicy Bypass -File C:\\t\\load.ps1'" % (LOAD % (l, l)).replace("'", "''"), 60)
        time.sleep(4 + 6 * rnd.random()); arm(serial, on); a = .5 + 6 * rnd.random(); time.sleep(a); arm(serial, 0); b = 1.5 * rnd.random(); time.sleep(b)
        sh('dmsetup', 'suspend', '--noflush', '--nolockfs', serial); p = W + '/photo'
        with open(raw, 'rb') as f, open(p, 'wb') as g: f.seek(MB); g.write(f.read(SIZE * MB))
        sh('dmsetup', 'resume', serial)
        rep = 'needs_recovery' in sh('dumpe2fs', '-h', p).stdout; rep and sh('e2fsck', '-y', '-E', 'journal_only', p); x = sh('e2fsck', '-fn', p); dirs = len(re.findall(r'd\d+', sh('debugfs', '-R', 'ls -p /', p).stdout))
        tot[on][0] += 1; tot[on][1] += x.returncode != 0
        if x.returncode: open('%s/refuse-%d.fsck' % (OUT, i), 'w').write(x.stdout + x.stderr); say('e2fsck', re.sub(r'\s+', ' ', x.stdout)[:700])
        o = ps("'x' | Set-Content C:\\t\\stop; foreach ($k in 1..60) { if (Test-Path C:\\t\\load.n) { break }; Start-Sleep 1 }; \"made $(Get-Content C:\\t\\load.n), errors: $((Get-Content C:\\t\\load.err -EA SilentlyContinue | Group | %% { \"$($_.Count)x $($_.Name -replace 'd\\d+.*', '')\" }) -join '; ')\"" .replace('%%', '%'), 200)
        rec('round %d %s' % (i, 'refused %.1f s, unplugged %.1f s later' % (a, b) if on else 'control'), 'e2fsck=%d replayed=%s folders=%d; %s' % (x.returncode, rep, dirs, re.sub(r'\s+', ' ', o)[:300]))
        do('dismount', l, t=900); ps('Set-Disk %s -IsOffline $true' % n, 200); open('/dev/mapper/' + serial, 'r+b').write(start); os.sync()
    rec('unplugged after refused writes', 'not clean %d of %d; without refusal %d of %d' % (tot[1][1], tot[1][0], tot[0][1], tot[0][0]))
def append(serial, l, kind):
    """Noncached writes that extend a file: the refused part must not become a part of it."""
    attach(serial, l); events(serial + ' before'); arm(serial); rec('nobuf ' + serial, do('raw', '%s:\\nobuf' % l, 54, FILE, 'nobuf', t=600)); end(serial, l, kind, [('nobuf', 54, FILE)])
def invalidate(serial, l, kind):
    """FSCTL_INVALIDATE_VOLUMES with an open file: the old mount must not write any more. kept must stay as it was before."""
    n = 4 * MB; attach(serial, l); rec('before ' + serial, do('write', l + ':\\kept', 60, n, 'keep') + ', volume flush ' + do('volflush', l)); do('close', l + ':\\kept'); time.sleep(20); events(serial + ' before')
    a = io(serial); rec('invalidate ' + serial, do('inval', l, '\\\\.\\GLOBALROOT\\' + ('Ntfs' if kind == 'ntfs' else 'Ext2Fsd'), n, t=300)); time.sleep(20); b = io(serial); rec('writes in the 20 s after it ' + serial, '%d, %d KiB' % (b[4] - a[4], (b[6] - a[6]) // 2))
    rec('old ' + serial, do('old', n, t=300)); time.sleep(20); c = io(serial); rec('writes of the old handle ' + serial, '%d, %d KiB' % (c[4] - b[4], (c[6] - b[6]) // 2))
    rec('mounted again ' + serial, do('format', l, t=120) + ', kept ' + do('read', l + ':\\kept', 60, n) + ', new file ' + do('write', l + ':\\new', 63, n, 'keep')); do('close', l + ':\\new')
    rec('old close ' + serial, do('oldclose', t=120)); rec('new file ' + serial, do('read', l + ':\\new', 63, n)); end(serial, l, kind, [('kept', 60, n), ('new', 63, n)])
MDL = "$v = (Get-ItemProperty HKLM:\\SOFTWARE -EA SilentlyContinue).ExtMdl; if ($v) { $v } else { 0 }"
def share(serial, l, kind):
    """Files written through a network share of this computer: the server can write in two steps (IRP_MN_MDL, IRP_MN_COMPLETE)."""
    attach(serial, l); events(serial + ' before'); rec('share ' + serial, ps("New-SmbShare -Name %s -Path '%s:\\' -FullAccess Everyone -EA Stop | Out-Null; $u = '\\\\127.0.0.1\\%s'; if (!(Test-Path $u)) { net use $u /user:Administrator 'Temp-Vm-Only-1' 2>&1 }; Test-Path $u" % (serial, l, serial), 200)); u = '\\\\127.0.0.1\\%s\\' % serial; fs = []; old = ps(MDL)
    for i, m in enumerate(('close', 'flush', 'through', 'nobuf')): rec('share %s %s' % (m, serial), do('raw', u + m, 80 + i, FILE, m, t=600)); fs.append((m, 80 + i, FILE))
    for name, seed, mode in (('hole', 1000, 'hole'), ('plain', 86, 'x')): rec('share %s %s' % (name, serial), do('write', u + name, seed, FILE, mode, t=600)); fs.append((name, seed, FILE))
    for i in range(1, 21): do('write', u + 's%d' % i, i, 7000 * i, 'x', quiet=True); fs.append(('s%d' % i, i, 7000 * i))
    rec('writes in two steps ' + serial, 'counter %s before, %s after' % (old, ps(MDL))); rec('read on the volume ' + serial, ' '.join('%s:%s' % (f, do('read', l + ':\\' + f, s, n, quiet=True)) for f, s, n in fs))
    ps('Remove-SmbShare -Name %s -Force' % serial); end(serial, l, kind, fs)
def layout(serial, name, seed, n):
    """What the pages of a file have on the disk: its data, zeros, or something else."""
    p = W + '/fs'; x = W + '/x'; open(x, 'wb').close(); sh('debugfs', '-R', 'dump /%s %s' % (name, x), p); got = np.fromfile(x, np.uint8); want = np.frombuffer(data(seed, n), np.uint8); runs = []
    for k in range(0, len(got), 4096):
        g = got[k:k + 4096]; c = 'good' if (g == want[k:k + 4096]).all() else 'zero' if not g.any() else 'other ' + bytes(g[:8]).hex() if not runs or not runs[-1][0].startswith('other') else runs[-1][0]
        if runs and runs[-1][0] == c: runs[-1][2] = k // 4096
        else: runs.append([c, k // 4096, k // 4096])
    rec('pages of %s %s' % (name, serial), '%d bytes: ' % len(got) + ', '.join('%d-%d %s' % (a, b, c) for c, a, b in runs[:40])); say(sh('debugfs', '-R', 'stat /' + name, p).stdout[-1500:])
def sharetrace(serial, l, kind):
    """The file damaged when it is written through a share, closed and opened again, with what the server asked for."""
    attach(serial, l); rec('share ' + serial, ps("New-SmbShare -Name %s -Path '%s:\\' -FullAccess Everyone -EA Stop | Out-Null; $u = '\\\\127.0.0.1\\%s'; if (!(Test-Path $u)) { net use $u /user:Administrator 'Temp-Vm-Only-1' 2>&1 }; Test-Path $u" % (serial, l, serial), 200)); u = '\\\\127.0.0.1\\%s\\' % serial; fs = []
    for name, m, path in (('warm', 'flush', u), ('tr1', 'close', u), ('tr3', 'close', u), ('tr4', 'flush', u), ('tr5', 'close', l + ':\\'), ('tr6', 'close', u)):
        s = 80 + len(fs); rec('%s %s %s' % (name, m, serial), do('raw', path + name, s, FILE, m, t=600)); fs.append((name, s, FILE))
        if name == 'tr1': ps("New-Item -Force HKLM:\\SOFTWARE\\ExtTr | Out-Null; Test-Path %s:\\xtrace" % l); o = ps("$k = Get-Item HKLM:\\SOFTWARE\\ExtTr; foreach ($n in ($k.GetValueNames() | sort)) { [Convert]::ToBase64String($k.GetValue($n)) }", 200); b''.join(base64.b64decode(y) for y in o.split()); say('TRACE of tr1'); [say('T ' + y) for y in b''.join(base64.b64decode(y) for y in o.split()).decode('latin1').splitlines()[:1500]]; ps('Remove-Item -Force HKLM:\\SOFTWARE\\ExtTr')
    ps('Remove-SmbShare -Name %s -Force' % serial); end(serial, l, kind, fs)
    for f, s, n in fs: layout(serial, f, s, n)
def mixed(serial, l, kind):
    """A part of a new file is read without the cache before the rest was written to the disk."""
    attach(serial, l); fs = []
    for i in range(10): how = ('closed', 'open')[i % 2]; rec('mixed %d %s %s' % (i, how, serial), do('mix', '%s:\\x%d' % (l, i), 60 + i, FILE, how, t=300)); fs.append(('x%d' % i, 60 + i, FILE))
    end(serial, l, kind, fs)
def busylock(serial, l, kind):
    """Files are created all the time: does a flush, a lock or a dismount of the volume still end?"""
    attach(serial, l)
    for i in range(3):
        n = start('load', l + ':', 40, 8, 0); time.sleep(5); ts = []
        for k in range(5): a = time.time(); r = do('volflush', l, t=300); ts.append('%s %.1f s' % (r, time.time() - a))
        a = time.time(); r = do('dismount', l, t=300); rec('round %d %s' % (i, serial), 'flushes: %s; %s in %.1f s; %s' % (', '.join(ts), r, time.time() - a, wait(n, 200, 'load')))
    end(serial, l, kind, [])
def photo(serial, name, seed, n):
    """Is the file already on the disk at this moment? Its blocks in KiB, to compare with the refused zones."""
    sh('dmsetup', 'suspend', '--noflush', '--nolockfs', serial); p = W + '/photo'; x = W + '/x'
    with open('%s/%s.raw' % (W, serial), 'rb') as a, open(p, 'wb') as b: a.seek(MB); b.write(a.read(SIZE * MB))
    sh('dmsetup', 'resume', serial); rep = 'needs_recovery' in sh('dumpe2fs', '-h', p).stdout; rep and sh('e2fsck', '-y', '-E', 'journal_only', p); open(x, 'wb').close(); sh('debugfs', '-R', 'dump /%s %s' % (name, x), p)
    got = np.fromfile(x, np.uint8); want = np.frombuffer(data(seed, n), np.uint8); bl = [int(y) for y in re.findall(r'\d+', sh('debugfs', '-R', 'blocks /' + name, p).stdout)]
    if len(got) != n: return 'NOT ON THE DISK (size %d)' % len(got)
    bad = [int(k) for k in np.unique(np.nonzero(got != want)[0] // 4096)]
    return ('on the disk' if not bad else 'NOT ON THE DISK (%d KiB)' % (4 * len(bad))) + (', blocks %d-%d KiB' % (4 * min(bl), 4 * max(bl)) if bl else '')
def kept(serial, l, kind):
    """The disk refuses a part of a file which is still in the cache, when somebody locks the volume, opens it alone, writes to it, opens the file without the cache, or asks for the removal of the disk. It accepts again later: nothing may be lost, and what is accepted must be on the disk (but not nobuf)."""
    n = attach(serial, l); fs = []; size = 4 * MB; wrong = []; dev = ps("(Get-CimInstance Win32_DiskDrive | ? Index -eq %s).PNPDeviceID" % n, 200); events(serial + ' before')
    for i, how in enumerate(('lock', 'lock', 'lock', 'lock', 'alone', 'alone', 'direct', 'direct', 'nobuf', 'part', 'part', 'part', 'remove')):
        f = 'k%d_%s' % (i, how); x = '%d,%d' % (30 + i, size) if how == 'part' else dev; arm(serial); r = do('keep', how, l, '%s:\\%s' % (l, f), 30 + i, size, x, t=300); a = photo(serial, f, 30 + i, size); arm(serial, 0); fs.append((f, 30 + i, size)); rec('%s, refused writes %s' % (f, serial), r + '; ' + a)
        t1 = time.time()
        while True: # the driver remembers what was refused, until Windows writes it again
            q = do('ask', how, l, '%s:\\%s' % (l, f), '%d,%d' % (30 + i, size) if how == 'part' else dev, t=300)
            if time.time() - t1 > 90 or not re.search('ERROR|error|refused', q): break
            time.sleep(3)
        q += ' after %d s' % (time.time() - t1); b = photo(serial, f, 30 + i, size); rec('%s, accepted again %s' % (f, serial), q + '; ' + b + ('; file ' + do('read', '%s:\\%s' % (l, f), 30 + i, size, t=300) if how != 'remove' else ''))
        for x, y in ((r.split(': ', 1)[-1], a), (q, b)):
            if how not in ('nobuf', 'part') and not re.search('ERROR|error|refused', x) and y.startswith('NOT'): wrong.append(f)
    rec('accepted before the file was on the disk ' + serial, ' '.join(wrong) or 'never'); time.sleep(3); events(serial + ' end'); check(serial, kind, fs)
def lost(serial, l, kind):
    """With the driver "forget": Windows believes that the refused pages are on the disk and never writes them again. Is the program that wrote them told once, even if somebody else has found the loss first? No old data without an error, and no volume that can't be locked any more."""
    attach(serial, l); size = 4 * MB; wrong = []; tried = 0; fs = [('filler', 50, 24 * MB)]; do('write', l + ':\\filler', 50, 24 * MB, 'close', t=300); do('volflush', l); events(serial + ' before')
    def no(name, cond): cond and wrong.append(name)
    for i, who in enumerate(('nobody', 'read', 'volume', 'lock')):
        f = 'l%d_%s' % (i, who); p = '%s:\\%s' % (l, f); a = (p, 51 + i, size); fs.append((f, 51 + i, size)); arm(serial); o = do('lost', 'open', *a, t=300)
        if who == 'lock': o += ', close ' + do('lost', 'close', *a)
        time.sleep(15); arm(serial, 0); time.sleep(35); ph = photo(serial, f, 51 + i, size); forgotten = ph.startswith('NOT'); tried += forgotten; rec('%s %s' % (f, serial), o + '; 50 s later: ' + ph)
        if who == 'lock':
            t1 = time.time()
            while True:
                q = do('ask', 'lock', l, p, '', t=300)
                if time.time() - t1 > 90 or not re.search('ERROR|error|refused', q): break
                time.sleep(3)
            rec('%s, lock %s' % (f, serial), '%s after %d s' % (q, time.time() - t1)); no(f + ' lock', re.search('ERROR|error|refused', q))
        else:
            if who == 'read': rec('%s, read first %s' % (f, serial), do('lost', 'read', *a, t=300))
            if who == 'volume': rec('%s, volume flushed first %s' % (f, serial), do('volflush', l, t=300))
            x = [do('lost', 'flush', *a, t=300) for _ in range(3)]; rec('%s, three flushes by the writer %s' % (f, serial), ' / '.join(x)); no(f + ' first flush', forgotten and x[0] == 'ok'); no(f + ' last flush', x[2] != 'ok')
        r = do('lost', 'read', *a, t=300); rec('%s, read without the cache %s' % (f, serial), r); no(f + ' read', who != 'lock' and ' 0 old' not in r); no(f + ' read', forgotten and who != 'lock' and ' 0 refused' in r)
        if who != 'lock': do('lost', 'close', *a)
        w = do('lost', 'through', *a, t=300); ph = photo(serial, f, 51 + i, size); r = do('lost', 'read', *a, t=300); rec('%s, written again %s' % (f, serial), '%s; %s; %s' % (w, ph, r)); no(f + ' written again', w != 'ok' or ph.startswith('NOT') or ' 0 refused' not in r)
    a = (l + ':\\through', 57, size); fs.append(('through', 57, size)); arm(serial); w = do('lost', 'through', *a, t=300); ph = photo(serial, 'through', 57, size); arm(serial, 0); rec('write-through while the disk refuses ' + serial, w + '; ' + ph); no('write-through', w == 'ok' and ph.startswith('NOT')); tried += ph.startswith('NOT')
    w = do('lost', 'through', *a, t=300); ph = photo(serial, 'through', 57, size); rec('write-through again ' + serial, w + '; ' + ph); no('write-through again', w != 'ok' or ph.startswith('NOT'))
    rec('WRONG ' + serial, (', '.join(wrong) or 'nothing') + '; refused and forgotten in %d of 5 files' % tried); time.sleep(3); events(serial + ' end'); check(serial, kind, fs)
def through(serial, l, kind):
    """A disk that loses its power right after a write to a file opened for write-through: is the file there, with its size and its data?"""
    attach(serial, l); events(serial + ' before'); fs = []; tot = {}
    for i in range(20):
        mode = ('cached', 'nobuf')[i % 2]; part = (5000, 8192)[i % 2]; f = 't%d' % i; time.sleep(6); w = do('append', l + ':\\' + f, 90 + i, 3, part, mode); t = time.time()
        sh('dmsetup', 'suspend', '--noflush', '--nolockfs', serial); t = time.time() - t; p = W + '/photo'
        with open('%s/%s.raw' % (W, serial), 'rb') as a, open(p, 'wb') as b: a.seek(MB); b.write(a.read(SIZE * MB))
        sh('dmsetup', 'resume', serial); rep = 'needs_recovery' in sh('dumpe2fs', '-h', p).stdout; rep and sh('e2fsck', '-y', '-E', 'journal_only', p); x = W + '/x'; open(x, 'wb').close(); sh('debugfs', '-R', 'dump /%s %s' % (f, x), p)
        got = open(x, 'rb').read(); good = got == data(90 + i, 3 * part); tot.setdefault(mode, []).append(good); rec('round %d %s %s' % (i, mode, serial), '%s, photo %d ms later: %s, e2fsck=%d, replayed=%s' % (w, t * 1000, 'intact' if good else '%d of %d bytes%s' % (len(got), 3 * part, '' if len(got) != 3 * part else ', WRONG DATA'), sh('e2fsck', '-fn', p).returncode, rep))
        do('oldclose'); fs.append((f, 90 + i, 3 * part))
    rec('on the disk when the write has returned ' + serial, ', '.join('%s %d of %d' % (m, sum(v), len(v)) for m, v in tot.items())); end(serial, l, kind, fs)
def flushes(serial):
    """Number of times Windows asked this disk to empty its own cache."""
    i = [x[0] for x in LIST].index(serial); return int(re.search(r'(?m)^s%d\b.*?flush_operations=(\d+)' % i, mon('info blockstats').replace('\r', ''))[1])
def inplace(serial, l, kind):
    """Small writes to a file opened for write-through: is the cache of the disk emptied before the answer, also when only data changes, and how long does it take?"""
    attach(serial, l); fs = []
    for i, (mode, part) in enumerate((('cached', 4096), ('nobuf', 4096))):
        f = 'w%d' % i; do('append', l + ':\\' + f, 5, 1, part, mode); time.sleep(12)
        for how in ('place', 'end', 'place'):
            a = flushes(serial); w = do('small2', 200, part, how, t=600); b = flushes(serial); rec('small writes %s %s %s' % (how, mode, serial), '%s, disk cache emptied %d times' % (w, b - a)); time.sleep(7)
        do('oldclose')
    end(serial, l, kind, fs)
def hot(serial, l, kind):
    """Forced dismounts while three files are written: nothing may reach the disk afterwards, and the blocks that are written exist already."""
    n = 16 * MB; attach(serial, l); moved = 0
    for k in range(3): do('write', l + ':\\hot%d' % k, 70 + k, n, 'keep'); do('close', l + ':\\hot%d' % k)
    do('volflush', l)
    for i in range(10):
        r = do('hot', l, n, t=300); a = io(serial); time.sleep(8); b = io(serial); moved += b[4] != a[4]
        rec('round %d %s' % (i, serial), '%s; %d writes in the 8 s after it, %d KiB; %s; mounted again: %s %s' % (r, b[4] - a[4], (b[6] - a[6]) // 2, do('hotstop', t=300), do('format', l, t=120), '/'.join(do('read', l + ':\\hot%d' % k, 70 + k, n) for k in range(3))))
    rec('rounds with writes after the dismount ' + serial, moved); events(serial + ' rounds'); end(serial, l, kind, [('hot%d' % k, 70 + k, n) for k in range(3)])
def calls(serial, l, kind):
    attach(serial, l); events(serial + ' before'); arm(serial); fs = []
    for i, m in enumerate(('close', 'flush', 'close2', 'lazy')): rec('%s %s' % (m, serial), do('raw', '%s:\\%s' % (l, m), 50 + i, FILE, m.strip('2'), t=600)); fs.append((m, 50 + i, FILE)); time.sleep(20); events('%s %s' % (serial, m))
    end(serial, l, kind, fs)
def meta(serial, l, kind):
    attach(serial, l); events(serial + ' before'); arm(serial); fs = []
    for i in range(1, 25): fs.append(('m%d' % i, i, 50000)); r = do('raw', '%s:\\m%d' % (l, i), i, 50000, 'close' if i % 2 else 'flush', t=600); i > 4 and i < 23 or rec('metadata %s file %d' % (serial, i), r)
    time.sleep(45); events(serial + ' metadata'); rec('volume flush ' + serial, do('volflush', l, t=600)); end(serial, l, kind, fs)

THREE = [(46 * MB, 65536), (110 * MB, 65536), (182 * MB, 65536)]
LIST = [('ECOPY', 'ext4', THREE, copies, 'R'), ('ECALL', 'ext4', DATA, calls, 'S'), ('JMETA', 'ext4-nojournal', 'meta', meta, 'W'), ('NCOPY', 'ntfs', THREE, copies, 'N'), ('EPROT', 'ext4', [], protect, 'P'), ('NPROT', 'ntfs', [], protect, 'Q')]
if NAME == 'next': LIST = [('EREF', 'ext4', [(0, SIZE * MB)], refuse, 'R')]
if NAME == 'n119': LIST = [x for x in LIST if x[0] in ('ECOPY', 'EPROT', 'NPROT')]
if NAME == 'append': LIST = [('EAPP', 'ext4', [(m * MB + MB // 2, 65536) for m in range(20, 250) if not 120 <= m <= 140], append, 'R')]
if NAME in ('inval', 'invold'): LIST = [('EINV', 'ext4', [], invalidate, 'R'), ('JINV', 'ext4-nojournal', [], invalidate, 'S'), ('TINV', 'ext3', [], invalidate, 'T'), ('NINV', 'ntfs', [], invalidate, 'N'), ('EHOT', 'ext4', [], hot, 'U'), ('THOT', 'ext3', [], hot, 'V'), ('JHOT', 'ext4-nojournal', [], hot, 'W'), ('NHOT', 'ntfs', [], hot, 'X')]
if NAME in ('share', 'shareold'): LIST = [('ESHA', 'ext4', [], share, 'R'), ('TSHA', 'ext3', [], share, 'S'), ('NSHA', 'ntfs', [], share, 'N')]
if NAME in ('thru', 'thruold'): LIST = [('ETHR', 'ext4', [], through, 'R'), ('JTHR', 'ext4-nojournal', [], through, 'S'), ('TTHR', 'ext3', [], through, 'T')]
if NAME in ('thru', 'thruold'): LIST += [('ESHA', 'ext4', [], share, 'U'), ('TSHA', 'ext3', [], share, 'V'), ('NSHA', 'ntfs', [], share, 'W'), ('EINP', 'ext4', [], inplace, 'H'), ('JINP', 'ext4-nojournal', [], inplace, 'I'), ('TINP', 'ext3', [], inplace, 'J'), ('NINP', 'ntfs', [], inplace, 'K')]
if NAME == 'strace': LIST = [('ETRA', 'ext4', [], sharetrace, 'R'), ('TTRA', 'ext3', [], sharetrace, 'S'), ('EMIX', 'ext4', [], mixed, 'T'), ('TMIX', 'ext3', [], mixed, 'U'), ('NMIX', 'ntfs', [], mixed, 'V'), ('EBUS', 'ext4', [], busylock, 'W'), ('TBUS', 'ext3', [], busylock, 'H'), ('NBUS', 'ntfs', [], busylock, 'I')]
if NAME == 'kept': PART = [(m * MB + MB // 2, 65536) for m in range(20, 250) if not 120 <= m <= 140]; LIST = [('EKEP', 'ext4', PART, kept, 'R'), ('TKEP', 'ext3', PART, kept, 'S'), ('JKEP', 'ext4-nojournal', PART, kept, 'T')]
if NAME == 'lost': PART = [(m * MB + MB // 2, 65536) for m in range(20, 250) if not 120 <= m <= 140]; LIST = [('ELOS', 'ext4', PART, lost, 'R'), ('TLOS', 'ext3', PART, lost, 'S'), ('JLOS', 'ext4-nojournal', PART, lost, 'T')]
for i, x in enumerate(LIST): disk(x[0], x[1], x[2], i + 1)
c = ['qemu-system-x86_64', '-enable-kvm', '-machine', 'pc', '-cpu', 'host,pmu=off', '-smp', '4', '-m', '6G', '-drive', 'if=ide,index=0,format=raw,file=%s/win.raw,cache=unsafe' % W, '-device', 'ich9-ahci,id=ahci0', '-device', 'ich9-ahci,id=ahci1',
     '-nic', 'user,model=e1000e,restrict=on' if NAME.startswith(('thru', 'share', 'strace')) else 'none', '-vga', 'std', '-display', 'none', '-chardev', 'socket,id=ser,path=%s/ser,server=on,wait=off,logfile=%s/serial.log' % (W, OUT), '-serial', 'chardev:ser', '-monitor', 'unix:%s/mon,server,nowait' % W, '-rtc', 'base=localtime']
if os.path.exists(W + '/v.fd'): c += ['-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd', '-drive', 'if=pflash,format=raw,file=%s/v.fd' % W]
def back(x): return '/dev/mapper/' + x if VAR == 'dm' else '%s/%s.raw' % (W, x) if VAR == 'plain' else 'blkdebug:%s/%s.conf:%s/%s.raw' % (W, x, W, x)
for i, x in enumerate(LIST): c += ['-drive', 'if=none,id=s%d,format=raw,file=%s,cache=%s,werror=report,rerror=report' % (i, back(x[0]), 'none' if VAR == 'dm' else 'writeback'), '-device', 'ide-hd,bus=ahci%d.%d,drive=s%d,serial=%s' % (i // 6, i % 6, i, x[0])]
q = subprocess.Popen(c); time.sleep(3); assert q.poll() is None
ser = socket.socket(socket.AF_UNIX); ser.connect(W + '/ser'); threading.Thread(target=reader, daemon=True).start()
code = 0
try:
    for i in range(80):
        try: hello.get(timeout=30); break
        except queue.Empty: i % 4 or screen('boot-%02d' % i)
    else: screen('no-start'); raise SystemExit('Windows did not start')
    time.sleep(10); do('ping')
    if os.environ.get('PROBE'):
        for x in ('Get-Date', '(Get-PhysicalDisk | Out-String)', '(Get-Disk | Out-String)', "'list disk' | Set-Content C:\\t\\l.txt; (diskpart /s C:\\t\\l.txt | Out-String)", "Get-WinEvent -FilterHashtable @{ LogName = 'System'; Level = 1, 2, 3 } | Group ProviderName, Id | % { \"$($_.Count) $($_.Name) $($_.Group[0].Message)\" }"):
            t = time.time()
            try: r = ps(x, 400)
            except Hang as e: r = 'HANG'
            rec('probe %.0f s: %s' % (time.time() - t, x[:40]), re.sub(r'\s+', ' ', r))
        screen('probe'); LIST = LIST[:1]
    for s, k, z, f, l in LIST: scenario('%s on %s' % (f.__name__, s), f, s, l, k); arm(s, 0)
except (SystemExit, queue.Empty) as e: say('END', repr(e)); code = 1
screen('end')
try: ps('Stop-Computer -Force', 20)
except Exception: pass
t = time.time()
try: q.wait(600); rec('shutdown', '%.0f s' % (time.time() - t))
except subprocess.TimeoutExpired: rec('shutdown', 'HANG, still running after 600 s'); screen('shutdown'); mon('nmi'); time.sleep(240); mon('quit'); time.sleep(3); q.kill()
json.dump(results, open(OUT + '/results.json', 'w'), indent=1); print('\n==== RESULTS', NAME); [print(a, ':', b) for a, b in results]; sys.exit(code)
