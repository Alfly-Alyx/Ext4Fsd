#!/usr/bin/env python3
"""run.py NAME TEST : one test of one build of the driver in the VM. A blue screen restarts Windows, its code is then read from the event log."""
import base64, os, queue, re, socket, subprocess, sys, threading, time
W, OUT, NAME, TEST = '/mnt/w', 'out', sys.argv[1], sys.argv[2]
T0 = time.time(); results = []

def say(*a):
    l = '%7.1f ' % (time.time() - T0) + ' '.join(str(x) for x in a); print(l, flush=True); open(OUT + '/log.txt', 'a').write(l + '\n')
def data(seed, n): return bytes((i * 31 + seed * 7 + (i >> 8) * 13 + (i >> 16)) & 255 for i in range(n))
def sh(*c): return subprocess.run(c, capture_output=True, text=True, errors='replace')
class Crash(Exception): pass

# ---- disks : 128 byte inodes, a folder of 3000 files, some larger files
def disk(serial, fs, opt):
    d = W + '/src'
    if not os.path.isdir(d):
        os.makedirs(d + '/many')
        for i in range(3000): open('%s/many/rec_%05d_camera.264' % (d, i), 'wb').write(data(i, 700))
        for i in range(1, 9): open('%s/big%d.264' % (d, i), 'wb').write(data(i, 1 << 20))
        os.symlink('big1.264', d + '/link1'); os.symlink('many/rec_00001_camera.264', d + '/link2')
    p = '%s/%s.fs' % (W, serial); f = '%s/%s.raw' % (W, serial); sh('truncate', '-s', '511M', p)
    r = sh('mkfs.' + fs, '-q', '-F', '-b', '4096', '-d', d, *opt, p); assert r.returncode == 0, r.stderr
    say(serial, [l for l in sh('dumpe2fs', '-h', p).stdout.split('\n') if re.match('Filesystem features|Inode size', l)])
    sh('truncate', '-s', '512M', f); subprocess.run(['sfdisk', '-q', f], input='2048,1046528,7\n', text=True, check=True)
    subprocess.run(['dd', 'if=' + p, 'of=' + f, 'bs=1M', 'seek=1', 'conv=notrunc', 'status=none'], check=True)
    if TEST != 'reformat': os.remove(p)
def check(serial):
    p = '%s/%s.fs' % (W, serial); subprocess.run(['dd', 'if=%s/%s.raw' % (W, serial), 'of=' + p, 'bs=1M', 'skip=1', 'count=511', 'status=none'], check=True)
    r = sh('e2fsck', '-fn', p); rec('e2fsck ' + serial, '%d %s' % (r.returncode, '' if not r.returncode else r.stdout[:600]))
def rec(what, value): say('##', what, ':', value); results.append((what, value))

# ---- virtual machine
mlock = threading.Lock()
def mon(cmd):
    with mlock: return mon1(cmd)
def mon1(cmd):
    s = socket.socket(socket.AF_UNIX); s.settimeout(10); s.connect(W + '/mon'); o = b''
    try:
        while not o.endswith(b'(qemu) '): o += s.recv(4096)
        s.sendall(cmd.encode() + b'\n'); o = b''
        while not o.endswith(b'(qemu) '):
            d = s.recv(4096)
            if not d: break
            o += d
    except socket.timeout: pass
    s.close(); t = o.decode(errors='replace').split('\n', 1)[-1].replace('(qemu) ', '').strip()
    if t: say('monitor', cmd, '->', t)
    return t
def screen(tag): mon('screendump %s/s.ppm' % W); time.sleep(1); sh('convert', W + '/s.ppm', '-resize', '60%', '%s/screen-%s.png' % (OUT, tag))
def watch():
    # prints the text of the blue screens, Windows doesn't always keep a dump
    last = 0
    while q.poll() is None:
        try: mon('screendump %s/w.ppm' % W)
        except OSError: pass
        c = sh('convert', W + '/w.ppm', '-resize', '1x1!', '-format', '%[fx:int(255*r)] %[fx:int(255*g)] %[fx:int(255*b)]', 'info:').stdout.split()
        if len(c) == 3 and int(c[0]) < 40 and int(c[2]) > 180 and time.time() - last > 8:
            time.sleep(1.5); mon('screendump %s/w.ppm' % W); last = time.time(); sh('convert', W + '/w.ppm', '-negate', '-colorspace', 'gray', '-resize', '200%', W + '/w.png')
            say('SCREEN', ' '.join(sh('tesseract', W + '/w.png', '-').stdout.split())[-400:])
        time.sleep(0.8)
replies = {}; hello = queue.Queue(); boots = 0; cv = threading.Condition(); ser = None; num = 0
def reader():
    global boots
    b = b''
    while True:
        try: d = ser.recv(4096)
        except OSError: return
        if not d: return
        b += d
        while b'\n' in b:
            l, b = b.split(b'\n', 1); l = l.decode(errors='replace').strip(); i = l.find('HELLO')
            if i >= 0:
                say(l[i:]); hello.put(l)
                with cv: boots += 1; cv.notify_all()
            m = re.search(r'R\|(\d+)\|(.*)', l)
            if m:
                with cv: replies[int(m[1])] = m[2]; cv.notify_all()
def do(*c, t=60, quiet=False):
    global num
    num += 1; n = num; what = ' '.join(str(x) for x in c)[:80]; t1 = time.time(); b0 = boots
    ser.sendall(('%d|' % n + '|'.join(str(x) for x in c) + '\n').encode())
    with cv:
        cv.wait_for(lambda: n in replies or boots != b0, t)
        r = replies.pop(n, None)
    if r is None:
        if boots == b0:
            # a hang : a memory dump is forced, and read by the job kd
            screen('no-answer'); open(OUT + '/hang', 'w').write(what); say('HANG, memory dump'); mon('nmi')
            with cv: cv.wait_for(lambda: boots != b0, 900)
        raise Crash('%s: %s' % (what, 'Windows restarted' if boots != b0 else 'no answer, no restart'))
    if not quiet: say(what, '->', r, '(%.1f s)' % (time.time() - t1))
    return r
def ps(script, t=90): return do('ps', base64.b64encode(("$ProgressPreference='SilentlyContinue';" + script).encode('utf-16le')).decode(), t=t, quiet=True)
def attach(serial, letter):
    o = ps("""$ErrorActionPreference='SilentlyContinue'; $d = Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq '%s' }
if ($d.IsOffline) { Set-Disk $d.Number -IsOffline $false }; if ($d.IsReadOnly) { Set-Disk $d.Number -IsReadOnly $false }; Start-Sleep 2
"select disk $($d.Number)", 'select partition 1', 'remove all noerr', 'assign letter=%s' | Set-Content C:\\t\\dp-%s.txt; $o = diskpart /s C:\\t\\dp-%s.txt | Select -Last 2
"disk=$($d.Number) $($o -join ' ')" """ % (serial, letter, letter, letter), 120)
    f = do('format', letter, t=60); rec('attach ' + serial, o + ', file system ' + f)
    if not f.upper().startswith('EXT'): raise SystemExit('TEST NOT VALID, volume not mounted')

# ---- tests
def browse(l, write):
    """What a user does with a card: list, read, look at the properties."""
    rec('list ' + l, do('list', l + ':\\many', t=120))
    rec('extended attributes ' + l, do('ea', l + ':\\many', 300, t=180))
    rec('read ' + l, ', '.join(do('read', '%s:\\many\\rec_%05d_camera.264' % (l, i), i, 700, quiet=True) for i in (0, 1500, 2999)) + ', ' + do('read', l + ':\\big3.264', 3, 1 << 20))
    rec('links ' + l, do('read', l + ':\\link1', 1, 1 << 20) + ', ' + do('read', l + ':\\link2', 1, 700))
    if write:
        rec('write ' + l, do('small', l + ':\\new', 300, t=300))
        rec('set times ' + l, do('touch', l + ':\\many', 500, t=120))
        rec('extended attributes after writing ' + l, do('ea', l + ':\\new', 300, t=180))
def t_inode():
    for s, l in (('EXT3', 'P'), ('EXT4', 'Q'), ('EXT4L', 'R')): attach(s, l); browse(l, True)
    for l in 'PQR': rec('dismount ' + l, do('dismount', l, t=90))
def t_natural():
    for s, l in (('EXT3', 'P'), ('EXT4', 'Q')): attach(s, l)
    end = time.time() + 900; n = 0
    while time.time() < end:
        n += 1
        for l in 'PQ':
            do('list', l + ':\\many', t=120, quiet=True); do('ea', l + ':\\many', 3000, t=300, quiet=True); do('touch', l + ':\\many', 3000, t=300, quiet=True); do('read', '%s:\\big%d.264' % (l, n % 8 + 1), n % 8 + 1, 1 << 20, quiet=True)
        if n % 10 == 0: say('round', n)
    rec('rounds without a blue screen in 15 minutes', n)
def t_btrfs():
    for s, l in (('EXT3', 'P'), ('EXT4L', 'R')): attach(s, l); browse(l, False)
    rec('start WinBtrfs', ps("sc.exe create btrfs type= kernel start= demand binPath= C:\\t\\btrfs.sys | Out-Null; (sc.exe start btrfs | Select-String STATE, FAILED) -join ' '; Start-Sleep 20; (sc.exe query btrfs | Select-String STATE) -join ' '"))
    browse('P', False)
def t_nofo():
    attach('EXT3', 'P'); browse('P', False)
    rec('request without a file object', ps("sc.exe create nofo type= kernel start= demand binPath= C:\\t\\nofo.sys | Out-Null; (sc.exe start nofo) -join ' '"))
    browse('P', False); rec('dismount P', do('dismount', 'P', t=90))
def t_unplug():
    import random
    random.seed(1); seen = 0; t = time.time()
    # Windows must mount the card by itself, as with a real card reader
    ps("'san policy=OnlineAll', 'automount enable' | Set-Content C:\\t\\dp.txt; diskpart /s C:\\t\\dp.txt")
    for i in range(1, 91):
        if time.time() - t > 1500: break
        w = (0.3, 0.8, 1.5, 2.5, 4, 8)[i % 6] + random.random() / 2
        mon('drive_add 0 if=none,id=du%d,format=raw,file=%s/CARD.raw,cache=writeback' % (i, W)); mon('device_add usb-storage,bus=xhci.0,id=u%d,drive=du%d,serial=CARD,removable=on' % (i, i)); time.sleep(w)
        if i % 6 == 5:
            f = ps("$l = (Get-Volume | ? FileSystem -like 'EXT*' | select -First 1).DriveLetter; if ($l) { \"$l $((Get-ChildItem ${l}:\\many).Count)\" }"); seen += '3000' in f
        mon('device_del u%d' % i); time.sleep(random.choice((0.5, 2, 4))); do('ping', t=90, quiet=True)
        if i % 10 == 0: say('round', i, 'cards read', seen)
    rec('cards plugged', '%d, read by Windows %d' % (i, seen))
def t_media(write=False):
    # a card reader : the reader stays, the card goes out and comes back without being ejected in Windows
    import random
    random.seed(2); good = bad = 0; t = time.time(); cards = ['CARD.raw'] if write else ['CARD.raw', 'CARD2.raw']
    ps("'san policy=OnlineAll', 'automount enable' | Set-Content C:\\t\\dp.txt; diskpart /s C:\\t\\dp.txt")
    mon('eject -f card'); time.sleep(5); mon('change card %s/CARD.raw raw' % W); time.sleep(20)
    look = """$v = Get-Volume | ? { $_.DriveType -eq 'Removable' -and $_.DriveLetter -ne 'A' } | select -First 1; $l = $v.DriveLetter; if (!$l) { 'no letter'; exit }
try { "$l $($v.FileSystem) $([IO.Directory]::GetFiles("${l}:\\many").Count) $([IO.File]::ReadAllText("${l}:\\name.txt"))" } catch { "$l $($v.FileSystem) $($_.Exception.InnerException.Message)" }"""
    f = ps(look); rec('card', f)
    if '3000 CARD' not in f: raise SystemExit('TEST NOT VALID, card not mounted')
    for i in range(1, 151):
        if time.time() - t > 2100: break
        c = cards[i % len(cards)]
        mon('eject -f card'); time.sleep(random.choice((0.3, 1, 3, 12))); mon('change card %s/%s raw' % (W, c)); time.sleep(random.choice((1, 3, 6, 12))); do('ping', t=90, quiet=True)
        f = ps(look)
        if ('3000 ' + c[:-4]) not in f: time.sleep(5); f = ps(look)
        ok = f.endswith('3000 ' + c[:-4]); good += ok; bad += not ok
        if not ok and bad < 6: rec('round %d, expected %s' % (i, c), f)
        if write and ok: ps("[IO.File]::WriteAllText('%s:\\many\\..\\w%d.txt', 'round %d')" % (f[0], i, i))
        if i % 10 == 0: say('round', i, 'right', good, 'wrong', bad)
    if write: rec('files written', ps("$l = (Get-Volume | ? { $_.DriveType -eq 'Removable' -and $_.DriveLetter -ne 'A' } | select -First 1).DriveLetter; $g = Get-ChildItem \"${l}:\\w*.txt\"; \"$($g.Count), right $(@($g | ? { [IO.File]::ReadAllText($_.FullName) -eq ('round ' + $_.BaseName.Substring(1)) }).Count)\""))
    rec('cards changed', '%d, right content %d, wrong %d' % (i, good, bad))
def t_mediaw(): t_media(True)
def t_mediav(): t_media()
def objects(): return ps("& C:\\t\\objects.ps1", 120).strip()
def t_reformat():
    # ext4 -> NTFS or FAT32 -> ext4, while other programs open the volume; the ext4 volume is put back from the host
    attach('EXT4L', 'R'); num = ps("""(Get-Disk | ? { "$($_.SerialNumber)".Trim() -eq 'EXT4L' }).Number""").strip()
    ps("1..3 | % { Start-Process powershell -WindowStyle Hidden -ArgumentList '-ExecutionPolicy', 'Bypass', '-File', 'C:\\t\\hammer.ps1' }")
    t = time.time(); n = 0; good = back = 0; rec('objects before', objects())
    while time.time() - t < 2400:
        n += 1; fs = ('NTFS', 'FAT32')[n % 2]
        r = ps("""$ErrorActionPreference='Continue'; [IO.File]::Exists('R:\\link2') | Out-Null
$o = cmd /c "format R: /fs:%s /q /y /x" 2>&1; (New-Object IO.DriveInfo R).DriveFormat; [IO.File]::WriteAllText('R:\\a.txt', 'x'); [IO.File]::ReadAllText('R:\\a.txt')""" % fs, 180)
        ok = r.split() == [fs, 'x']; good += ok
        if not ok: say('format', n, fs, r.replace('\n', ' ')[:200])
        ps("Set-Disk %s -IsOffline $true; Start-Sleep 1" % num, 120)
        sh('dd', 'if=%s/EXT4L.fs' % W, 'of=%s/EXT4L.raw' % W, 'bs=1M', 'seek=1', 'conv=notrunc')
        r = ps("""$ErrorActionPreference='SilentlyContinue'; Set-Disk %s -IsOffline $false; Set-Disk %s -IsReadOnly $false
for ($i = 0; $i -lt 40; $i++) { $f = (New-Object IO.DriveInfo R).DriveFormat; if ("$f" -like 'EXT*') { break }; Start-Sleep -Milliseconds 250 }; "$f" """ % (num, num), 120)
        back += r.strip().upper().startswith('EXT')
        if n % 10 == 0: say('round', n, 'formatted', good, 'ext again', back, objects())
    rec('rounds', '%d, formatted %d, ext again %d' % (n, good, back)); time.sleep(30); rec('objects after', objects())
def t_online():
    # disks put online and offline again and again, while other programs open them
    ls = (('EXT3', 'P'), ('EXT4', 'Q'), ('EXT4L', 'R'))
    for d, l in ls: attach(d, l)
    ps("1..3 | % { Start-Process powershell -WindowStyle Hidden -ArgumentList '-ExecutionPolicy', 'Bypass', '-File', 'C:\\t\\hammer.ps1' }")
    t = time.time(); n = 0; good = 0
    while time.time() - t < 2400:
        n += 1
        r = ps("""$ErrorActionPreference='SilentlyContinue'; $d = Get-Disk | ? { "$($_.SerialNumber)".Trim() -like 'EXT*' }
foreach ($x in $d) { Set-Disk $x.Number -IsOffline $true; if (%d) { Start-Sleep -Milliseconds %d } }
foreach ($x in $d) { Set-Disk $x.Number -IsReadOnly $%s; Set-Disk $x.Number -IsOffline $false; Set-Disk $x.Number -IsReadOnly $false }
Start-Sleep -Milliseconds %d; $ok = 0; foreach ($l in 'P', 'Q', 'R') { for ($i = 0; $i -lt 20; $i++) { if ([IO.Directory]::Exists("${l}:\\many")) { $ok++; break }; Start-Sleep -Milliseconds 250 } }; "$ok" """ % (n % 2, n * 37 % 500, 'true' if n % 3 == 0 else 'false', n * 71 % 1500), 180)
        good += r.strip() == '3'
        if n % 5 == 0:
            for l in 'PQR':
                try: do('dismount', l, t=90, quiet=True)
                except Crash: raise
        if n % 10 == 0: say('round', n, 'all disks readable', good, objects())
    rec('rounds', '%d, all disks readable %d' % (n, good))
def t_flush():
    # the volume is flushed while the thread of the driver frees the Fcbs of closed files. So that this meets often, the
    # driver of this test waits one tick after each file that it flushes, and frees an Fcb after 2 seconds and not 120
    # (see the workflow). A flush that gets shorter in a round shows that Fcbs were freed
    attach('EXT4', 'Q')
    r = ps("""Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; using Microsoft.Win32.SafeHandles; public class V {
[DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] public static extern SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
[DllImport("kernel32", SetLastError = true)] public static extern bool FlushFileBuffers(SafeFileHandle h);
public static int Flush(string n) { using (SafeFileHandle h = CreateFileW(n, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero)) { if (h.IsInvalid) return Marshal.GetLastWin32Error(); return FlushFileBuffers(h) ? 0 : Marshal.GetLastWin32Error(); } } }'
[IO.Directory]::CreateDirectory('Q:\\f') | Out-Null; $n = 0; $r = 0; $bad = 0; $w = [Diagnostics.Stopwatch]::StartNew()
while ($w.Elapsed.TotalSeconds -lt 500) { $r++; for ($i = 0; $i -lt 500; $i++) { [IO.File]::Create("Q:\\f\\$r-$i").Dispose() }
$s = $w.ElapsedMilliseconds; $l = @(); do { $t = $w.ElapsedMilliseconds; $e = [V]::Flush('\\\\.\\Q:'); $n++; if ($e) { $bad++; $last = $e }; $l += $w.ElapsedMilliseconds - $t } while ($w.ElapsedMilliseconds - $s -lt 20000)
if ($r -le 3) { "round $r, ms: $(($l | select -First 12) -join ' ')" } }
"rounds $r, flushes $n, errors $bad $last" """, 800)
    rec('flushes while files are freed', r); rec('read', do('read', 'Q:\\big3.264', 3, 1 << 20))
def t_release():
    # Ext2ReleaseFcb of a folder, when a missing file in it was opened, while the thread of the driver frees the unused
    # Fcbs. The driver of this test waits 50 ms before it takes FcbLock there. Its thread comes once a second and frees
    # the Fcbs not used for 2 seconds, so each folder must be used again 2 to 3 seconds later: 34 to 48 folders in turn
    attach('EXT4', 'Q')
    r = ps("""1..48 | % { [IO.Directory]::CreateDirectory("Q:\\d\\$_") | Out-Null }
$n = 0; $bad = 0; $ms = @(); foreach ($c in 34, 38, 42, 46, 36, 40, 44, 48) { $w = [Diagnostics.Stopwatch]::StartNew(); $k = 0
while ($w.Elapsed.TotalSeconds -lt 60) { $k++; foreach ($i in 1..$c) { $n++; try { [IO.File]::Open("Q:\\d\\$i\\none", 'Open').Close(); $bad++ } catch { if ("$_" -notmatch 'find file') { $bad++; $last = "$_" } } } }
$ms += "$c=$([int]($w.ElapsedMilliseconds / $k))" }
"missing files opened $n, other answers $bad $last, ms for each turn of the folders: $($ms -join ' ')" """, 800)
    rec('missing files opened while folders are freed', r); rec('read', do('read', 'Q:\\big3.264', 3, 1 << 20))
def t_slow():
    attach('EXT4L', 'R'); attach('EXT3', 'P'); do('list', 'R:\\'); do('list', 'P:\\')
    for i, (d, l) in enumerate((('s2', 'R'), ('s0', 'P'))):
        # 1 MiB in about 40 seconds : longer than the wait of the driver, shorter than the one of Windows
        rec('fast read %s' % l, do('direct', l + ':\\big7.264', 7, 1 << 20)); mon('block_set_io_throttle %s 0 26000 0 0 0 0' % d); t = time.time()
        r = do('direct', l + ':\\big%d.264' % (5 + i), 5 + i, 1 << 20, t=200); rec('slow read %s' % l, '%s after %d s' % (r, time.time() - t)); time.sleep(20); mon('block_set_io_throttle %s 0 0 0 0 0 0' % d); time.sleep(5)
        rec('read again %s' % l, do('direct', l + ':\\big%d.264' % (5 + i), 5 + i, 1 << 20, t=120)); rec('list ' + l, do('list', l + ':\\many', t=120))

D = [('EXT3', 'ext3', ['-I', '128']), ('EXT4', 'ext4', ['-I', '128']), ('EXT4L', 'ext4', ['-I', '256'])]
for d in D: disk(*(d if TEST not in ('online', 'reformat') else (d[0], d[1], ['-I', '256'])))
MEDIA = TEST.startswith('media')
disk('CARD', 'ext4', ['-I', '256'] + (['-b', '1024'] if MEDIA else []))
if MEDIA:
    # two cards with the same UUID : like a card changed by a camera
    sh('cp', '--sparse=always', W + '/CARD.raw', W + '/CARD2.raw')
    for x in ('CARD', 'CARD2'):
        open(W + '/name.txt', 'w').write(x); r = sh('debugfs', '-w', '-R', 'write %s/name.txt name.txt' % W, '%s/%s.raw?offset=1048576' % (W, x)); say(x, r.stdout, r.stderr)
c = ['qemu-system-x86_64', '-enable-kvm', '-machine', 'pc', '-cpu', 'host', '-smp', '4', '-m', '6G', '-drive', 'if=ide,index=0,format=raw,file=%s/win.raw,cache=unsafe' % W, '-device', 'ich9-ahci,id=ahci', '-device', 'qemu-xhci,id=xhci',
     '-nic', 'none', '-vga', 'std', '-display', 'none', '-chardev', 'socket,id=ser,path=%s/ser,server=on,wait=off,logfile=%s/serial.log' % (W, OUT), '-serial', 'chardev:ser', '-monitor', 'unix:%s/mon,server,nowait' % W, '-rtc', 'base=localtime']
if os.path.exists(W + '/v.fd'): c += ['-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd', '-drive', 'if=pflash,format=raw,file=%s/v.fd' % W]
for i, (s, _, _) in enumerate(D): c += ['-drive', 'if=none,id=s%d,format=raw,file=%s/%s.raw,cache=writeback' % (i, W, s), '-device', 'ide-hd,bus=ahci.%d,drive=s%d,serial=%s' % (i, i, s)]
if MEDIA: c += ['-device', 'usb-bot,bus=xhci.0,id=bot', '-drive', 'if=none,id=card,format=raw,file=%s/CARD.raw,cache=writeback' % W, '-device', 'scsi-hd,bus=bot.0,drive=card,removable=on,vendor=Kingston,product=DataTraveler']
q = subprocess.Popen(c); time.sleep(3); assert q.poll() is None
threading.Thread(target=watch, daemon=True).start()
ser = socket.socket(socket.AF_UNIX); ser.connect(W + '/ser'); threading.Thread(target=reader, daemon=True).start()
code = 0
try:
    for i in range(36):
        try: hello.get(timeout=30); break
        except queue.Empty: i % 4 or screen('boot-%02d' % i)
    else: raise SystemExit('Windows did not start')
    try:
        time.sleep(10); say('verifier:', ps('(verifier /query | Select -First 12) -join " / "')); time.sleep(60); do('ping')
        globals()['t_' + TEST](); rec(TEST, 'FINISHED, no blue screen')
    except Crash as e:
        rec(TEST, 'CRASH during ' + str(e)); time.sleep(20)
        if os.path.exists('guest/verifier'):
            # Windows restarts again after a minute : stop it now, run.sh reads the dump from the disk
            try: rec('dump', ps('Write-VolumeCache C; "$(dir C:\\Windows\\Minidump\\*.dmp, C:\\Windows\\MEMORY.DMP -ErrorAction SilentlyContinue)"', 25))
            except Crash: pass
            raise SystemExit('stopped after the blue screen')
        if os.path.exists(OUT + '/hang'):
            rec('dump', ps('$o = -1; for ($i = 0; $i -lt 40; $i++) { $l = (Get-Item C:\\Windows\\MEMORY.DMP -ErrorAction SilentlyContinue).Length; if ($l -and $l -eq $o) { break }; $o = $l; Start-Sleep 10 }; Write-VolumeCache C; "$l"', 500))
        rec('event log', ps("(Get-WinEvent -FilterHashtable @{LogName='System'; Id=1001} -MaxEvents 3 | % { \"$($_.TimeCreated) $($_.ProviderName) $($_.Message)\" }) -join ' // '"))
        rec('minidump', ps("$f = Get-ChildItem C:\\Windows\\Minidump\\*.dmp | select -Last 1; $b = [IO.File]::ReadAllBytes($f.FullName); \"$($f.Name) $($b.Length)\""))
        rec('boots', ps("(Get-WinEvent -FilterHashtable @{LogName='System'; Id=1074,41,6008} -MaxEvents 6 | % { \"$($_.TimeCreated) $($_.Id) $($_.Message)\" }) -join ' // '"))
        rec('driver', ps("(Get-CimInstance Win32_SystemDriver -Filter \"Name='Ext2Fsd'\").State"))
except (SystemExit, queue.Empty, Crash) as e: say('END', repr(e)); code = 1
screen('end')
if any('CRASH' in str(v) for _, v in results) and os.path.exists('guest/verifier'):
    try: mon('quit')
    except OSError: pass
else:
    try: ps('Stop-Computer -Force', 20)
    except Exception: pass
try: q.wait(120)
except subprocess.TimeoutExpired: mon('quit'); time.sleep(3); q.kill()
for s, _, _ in D: check(s)
if MEDIA: check('CARD'); check('CARD2')
print('\n==== RESULTS', NAME, TEST); [print(a, ':', b) for a, b in results]; sys.exit(code)
