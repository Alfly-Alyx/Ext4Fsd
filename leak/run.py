#!/usr/bin/env python3
"""run.py NAME [TESTS, or part1, part2]: does the driver, or a program installed with it, lose memory? Repeats operations in the VM and
compares what is allocated (pool of Windows by tag, counters of the driver) after the same number of them, twice."""
import hashlib, json, base64, os, queue, random, re, shutil, socket, struct, subprocess, sys, threading, time
W, OUT, NAME = '/mnt/w', 'out', sys.argv[1]; ONLY = [x for x in (sys.argv[2] if len(sys.argv) > 2 else '').split(',') if x]
STOP = 'stop' in ONLY; ONLY = [x for x in ONLY if x != 'stop'] # keeps the memory dump of the first hang
T0 = time.time(); results = []; resets = 0
def say(*a):
    l = '%7.1f ' % (time.time() - T0) + ' '.join(str(x) for x in a); print(l, flush=True); open(OUT + '/log.txt', 'a').write(l + '\n')
def sh(*c, **k): return subprocess.run(c, capture_output=True, text=True, errors='replace', **k)
class Hang(Exception): pass
def rec(what, value): say('##', what, ':', value); results.append((what, value))

# ---- disks: MBR, one partition at 1 MiB (type 7: diskpart gives no letter to 0x83)
MB = 1 << 20; KEY = '%0128x' % random.Random(3).getrandbits(512)
def disk(serial, kind, size, sig, damage=None):
    f = '%s/%s.raw' % (W, serial); p = W + '/fs'; dev = p
    if os.path.exists(p): os.remove(p)
    with open(p, 'wb') as g: g.truncate(size * MB)
    if kind == 'luks':
        open(W + '/key', 'wb').write(bytes.fromhex(KEY)); r = sh('cryptsetup', 'luksFormat', '-q', '--type', 'luks2', '--sector-size', '512', '--cipher', 'aes-xts-plain64', '--key-size', '512', '--pbkdf', 'pbkdf2', '--pbkdf-force-iterations', '1000', '--master-key-file', W + '/key', p, input='x'); assert not r.returncode, r.stderr
        r = sh('cryptsetup', 'open', '--key-file', '-', p, 'lk', input='x'); assert not r.returncode, r.stderr; dev = '/dev/mapper/lk'
    c = ['mkntfs', '-F', '-Q', '-q', '-p', '2048', '-H', '255', '-S', '63', p] if kind == 'ntfs' else ['mke2fs', '-q', '-F', '-t', 'ext4', '-b', '4096', '-O', '^metadata_csum_seed,^orphan_file'] + (['-U', '11' * 4 + '-2222-3333-4444-555555555555', '-d', W + '/own'] if serial == 'OWNR' else []) + [dev]
    r = sh(*c); assert r.returncode == 0, r.stderr
    if kind == 'luks': os.sync(); sh('cryptsetup', 'close', 'lk')
    if damage:
        with open(p, 'r+b') as g: damage(g, p)
    b = bytearray(512); b[440:444] = struct.pack('<I', 0x5E590000 + sig); b[446:462] = struct.pack('<B3sB3sII', 0, b'\x20\x21\x00', 7, b'\xfe\xff\xff', 2048, size * 2048); b[510:] = b'\x55\xaa'
    with open(f, 'wb') as g, open(p, 'rb') as src:
        g.write(b); g.seek(MB)
        for i in range(size): g.write(src.read(MB))
        g.truncate((size + 4) * MB)
    say('disk', serial, kind, size, 'MiB', damage.__name__ if damage else '')
def flag(g, v): g.seek(1024 + 0x60); x = struct.unpack('<I', g.read(4))[0]; g.seek(1024 + 0x60); g.write(struct.pack('<I', x | v))
def block_of(p, inode): return int(re.search(r'located at block (\d+)', sh('debugfs', '-R', 'imap <%d>' % inode, p).stdout)[1])
def unknown_feature(g, p): flag(g, 0x40000000)
def bad_groups(g, p): g.seek(4096); g.write(b'\xa5' * 4096)
def no_root(g, p): g.seek(4096 * block_of(p, 2) + 256); g.write(b'\0' * 256)
def bad_journal(g, p): j = int(re.findall(r'\d+', sh('debugfs', '-R', 'blocks <8>', p).stdout)[0]); g.seek(4096 * j); g.write(b'\x5a' * 4096); flag(g, 4)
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
    global resets; resets += 1; screen(tag + '-hang'); c = open(W + '/s.ppm', 'rb').read()[-3:]; rec(tag, 'BLUE SCREEN' if c[2] > 180 and c[0] < 40 else 'no blue screen'); mon('nmi'); last = None; same = 0
    for i in range(40):
        time.sleep(10); mon('screendump %s/s.ppm' % W); time.sleep(1); h = hashlib.md5(open(W + '/s.ppm', 'rb').read()).hexdigest(); same = same + 1 if h == last else 0; last = h
        if same >= 5: break
    screen(tag + '-after-nmi'); 
    while not hello.empty(): hello.get()
    for k in list(plugged): mon('device_del ' + k); plugged.discard(k)
    for x in TABLE: arm(x, 0)
    mon('system_reset'); hello.get(timeout=900); time.sleep(5) # Windows makes the dump file when it starts again
    if resets > 5 or STOP: raise SystemExit('too many hangs')
plugged = set(); nplug = 0
def plug(serial, letter):
    global nplug; nplug += 1; k = 'u%d' % nplug
    mon('drive_add 0 if=none,id=d%s,format=raw,file=%s,cache=%s,werror=report,rerror=report' % (k, back(serial), 'none' if serial in TABLE else 'writeback')); mon('device_add usb-storage,bus=xhci.0,id=%s,drive=d%s,serial=%s,removable=on' % (k, k, serial)); plugged.add(k)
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
# ---- measures
COUNTERS = 'IrpContext Vcb Fcb Ccb Mcb Extent RwContext Vpb FileName McbName InodeName DirEntry DirPattern ReadDiskEvent ReadDiskBuffer BlockData Inodes NameEntries BufferHead'.split()
def snap(tag):
    pool, perf = do('snap', t=120, quiet=True).split('#'); p = {}
    for x in pool.split(';'):
        if x: k, v = x.split(':'); p[bytes.fromhex(k).decode('latin1')] = tuple(int(y) for y in v.split(','))
    try: q = dict(zip(COUNTERS, (int(x) for x in perf.split(','))))
    except ValueError: q = {}; say('counters:', perf)
    json.dump([p, q], open('%s/snap-%s.json' % (OUT, re.sub(r'\W+', '-', tag)), 'w')); return p, q
def compare(name, n, s):
    """s: three measures with n repetitions between them. Tells what grows both times, by one block or more for 5 repetitions."""
    bad = []; zero = (0, 0, 0, 0); least = max(3, n * .2)
    for t in sorted(set(s[1][0]) | set(s[2][0])):
        v = [x[0].get(t, zero) for x in s]; c = [x[0] + x[2] for x in v]; b = [x[1] + x[3] for x in v]
        if min(c[1] - c[0], c[2] - c[1]) >= least: bad.append((b[2] - b[0] + (1 << 40) * (re.match('E2|EXT|MDBJ', t) is not None), '%r +%.1f +%.1f blocks, %+d bytes each time' % (t, (c[1] - c[0]) / n, (c[2] - c[1]) / n, (b[2] - b[0]) // (2 * n))))
    for t in COUNTERS:
        c = [x[1].get(t, 0) for x in s]
        if min(c[1] - c[0], c[2] - c[1]) >= least: bad.append((1 << 41, 'counter %s %d %d %d' % (t, *c)))
    tot = [sum(v[1] + v[3] for v in x[0].values()) // 1024 for x in s]
    last = sorted(((sum(s[2][0].get(t, zero)[1::2]) - sum(s[1][0].get(t, zero)[1::2])) // 1024, t) for t in set(s[1][0]) | set(s[2][0]))[-4:]
    say('largest changes of the last batch, KiB:', last, 'IoFc:', [x[0].get('IoFc', zero) for x in s])
    rec(name, ('GROWS ' + '; '.join(x[1] for x in sorted(bad, reverse=True)[:14]) if bad else 'nothing grows') + ' | whole pool, KiB: %d %d %d | device objects: %d %d %d | driver: %s' % (*tot, *[x[0].get('Devi', zero)[0] + x[0].get('Devi', zero)[2] for x in s], ' '.join('%s=%d' % x for x in s[2][1].items() if x[1])))
def measure(name, n, cycle, letter=None, first=None, settle=12):
    """cycle(k) repeats the operation k times. The volume is dismounted before each measure, so that its cache does not count."""
    s = []
    for i, k in enumerate((first or max(2, n // 3), n, n)):
        r = cycle(k)
        if letter: do('dismount', letter, t=300, quiet=True)
        time.sleep(settle); s.append(snap('%s-%d' % (name, i)))
    say(name, 'x', n, '->', r); compare(name, n, s)
def repeat(op, l, t=1500): return lambda n: do('repeat', op, l, n, t=t, quiet=True)
def simple(op, serial, l, n): measure('%s %s' % (op, serial), n, repeat(op, l), None if op == 'volshare' else l)
def attach_any(serial, l):
    try: attach(serial, l)
    except Hang: raise
    except Exception as e: say(e)
def broken(serial, l): attach_any(serial, l); measure('damaged ' + serial, 25, repeat('damaged', l))
def luks(serial, l): attach_any(serial, l); measure('unlock and lock LUKS', 15, lambda n: do('luks', l, KEY, 16 * MB, n, t=900, quiet=True))
def usb(serial, l, how, n=8, first=2):
    """Volumes removed without a dismount: idle, while files are written, with open files, while the disk refuses the writes, after a reset of the key."""
    def cycle(m):
        for i in range(m):
            fresh(serial); f = '%s:\\held' % l; j = None
            try: k = plug(serial, l)
            except Hang: raise
            except Exception as e: k = 'u%d' % nplug; i or say(e) # not mounted
            r = do('luks', l, KEY, 16 * MB, 2, t=200, quiet=True) if how == 'luks' else do('repeat', 'damaged' if how == 'damaged' else 'small', l, 5, t=200, quiet=True)
            if how == 'busy': j = start('load', '%s:\\load' % l, 8, 3, 0); time.sleep(3)
            if how == 'open': r = [do('write', f + str(x), 5, 9000, 'keep', quiet=True) for x in range(3)]
            if how == 'refused': arm(serial); r = do('repeat', 'small', l, 5, t=300, quiet=True)
            if how == 'reset':
                j = start('load', '%s:\\load' % l, 40, 3, 0); time.sleep(3); sh('dmsetup', 'suspend', '--noflush', '--nolockfs', serial); time.sleep(24); sh('dmsetup', 'resume', serial); r = wait(j, 200, 'load around a reset')
            pull(k); time.sleep(3)
            if how == 'busy': r = wait(j, 120, 'load around a removal'); say(r)
            if how == 'open': r = [do('close', f + str(x), quiet=True) for x in range(3)]
            if how == 'refused': arm(serial, 0)
        return r
    measure('unplugged %s, %s' % (serial, how), n, cycle, first=first, settle=25)
    v = [counters().get('Vcb')]
    if v[0]: time.sleep(90); v.append(counters().get('Vcb'))
    rec('volumes of the driver after the removals (%s, %s), and 90 s later' % (serial, how), v)
def fresh(serial):
    """The same content each time, whatever the last removal has left."""
    f = '%s/%s.raw' % (W, serial); g = f + '.new'
    if not os.path.exists(g): shutil.copyfile(f, g); return
    if serial in TABLE: r = sh('dd', 'if=' + g, 'of=/dev/mapper/' + serial, 'bs=1M', 'oflag=direct'); assert not r.returncode, r.stderr
    else: os.remove(f); shutil.copyfile(g, f)
def refused(serial, l):
    attach(serial, l)
    def cycle(n):
        for i in range(n): arm(serial); r = do('repeat', 'small', l, 20, t=600, quiet=True); do('dismount', l, t=600, quiet=True); arm(serial, 0); do('dismount', l, t=600, quiet=True)
        return r
    measure('refused writes ' + serial, 8, cycle, first=2)
def forced(serial, l):
    """Forced dismounts while files are written."""
    for i in range(6): j = start('load', '%s:\\load%d' % (l, i), 8, 3, 0); time.sleep(3); say(do('dismount', l, t=300)); say(wait(j, 200, 'load around a dismount')); time.sleep(3)
def counters(): return dict(zip(COUNTERS, (int(x) for x in do('perf', quiet=True).split(','))))
def kept(serial, l):
    """The volume stays mounted: is there an end to what the driver keeps?"""
    w = lambda x: ' '.join('%s=%d' % (k, x[k]) for k in ('Fcb', 'Mcb', 'Extent', 'BufferHead')); o = []; do('repeat', 'list', l, 1, t=900, quiet=True)
    for i in range(5): do('load', '%s:\\load%d' % (l, i), 40, 4, 0, t=200, quiet=True); a = counters(); time.sleep(45); o.append('%s, 45 s later %s' % (w(a), w(counters())))
    rec('kept while mounted ' + serial, ' | '.join(o)); time.sleep(240); rec('kept, 4 minutes idle', w(counters()))
def held(serial, l):
    """Refused opens, volume still mounted: a file that stays referenced is never freed before the dismount, an unused one is after a while."""
    for op, n in (('absent', 1500), ('owned', 500)) if serial == 'OWNR' else (('absent', 1500),):
        do('dismount', l, t=300, quiet=True); a = counters(); say(do('repeat', op, l, n, t=900, quiet=True)); v = [a, counters()]
        for i in range(3): time.sleep(60); v.append(counters())
        rec('refused opens while mounted, %s x %d: before, after, then each minute' % (op, n), ' | '.join(' '.join('%s=%d' % (k, x[k]) for k in ('Fcb', 'Ccb', 'Mcb', 'McbName', 'NameEntries', 'DirEntry')) for x in v))
def clock(serial, l):
    """The clock jumps forward, as after a sleep of the computer, then the volume is used again."""
    v = lambda: counters()['BufferHead']; o = []
    for jump in (0, 0, 600, 0, 0, 600, 0, 0):
        do('repeat', 'list', l, 2, t=900, quiet=True)
        if jump: ps('Set-Date (Get-Date).AddSeconds(%d)' % jump)
        do('repeat', 'files', l, 60, t=600, quiet=True); a = v(); time.sleep(40); o.append('%s%d, 40 s later %d' % ('JUMP ' if jump else '', a, v()))
    rec('buffers of %s around clock jumps' % serial, ' | '.join(o)); do('dismount', l, t=300); time.sleep(10); rec('buffers after the dismount', v())
def program(name, n, cycle, exe):
    v = []
    for k in (n // 2, n, n): r = cycle(k); time.sleep(8); v.append([int(x) for x in do('proc', exe, quiet=True).split(',')])
    say('what was done', r); rec('%s, %s, x %d' % (exe, name, n), ' | '.join('%s %s' % (t, ' '.join(str(x[i]) for x in v)) for i, t in enumerate(('handles', 'private bytes', 'threads', 'GDI', 'USER'))))
DIR = "$d = 'C:\\Program Files\\Ext2Fsd'; "
def service():
    rec('service', ps(DIR + 'mkdir $d -Force | Out-Null; Copy-Item C:\\t\\Ext2Srv.exe, C:\\t\\Ext2Mgr.exe, C:\\t\\*.dll $d; Start-Process $d\\Ext2Srv.exe /installasservice -Wait; Start-Service Ext2Srv; (Get-Service Ext2Srv).Status', 200)); time.sleep(5)
    program('clients of its pipe', 200, repeat('pipe', '-'), 'Ext2Srv')
    def cycle(n):
        for i in range(n): k = plug('USB', 'U'); pull(k); time.sleep(4)
    program('disks plugged and removed', 8, cycle, 'Ext2Srv')
def manager(): ps(DIR + 'Start-Process $d\\Ext2Mgr.exe'); time.sleep(20); screen('manager'); program('window refreshed', 60, repeat('refresh', '-'), 'Ext2Mgr'); screen('manager-end')

SIZES = dict(EXT4=('ext4', 700, None, 'R'), NTFS=('ntfs', 700, None, 'N'), LUKS=('luks', 200, None, 'K'), DFEAT=('ext4', 300, unknown_feature, 'F'), DGRP=('ext4', 300, bad_groups, 'G'), DROOT=('ext4', 300, no_root, 'H'), DJNL=('ext4', 300, bad_journal, 'J'), WERR=('ext4', 300, None, 'W'), WERN=('ntfs', 300, None, 'P'), OWNR=('ext4', 200, None, 'Q'), USB=('ext4', 150, None, 'U'), USBN=('ntfs', 150, None, 'V'), USBD=('ext4', 150, None, 'X'), USBG=('ext4', 150, bad_groups, 'Y'), USBL=('luks', 150, None, 'Z'))
os.makedirs(W + '/own/owned') # files of root, read only for the user that is set for this volume in go.ps1
for i in range(2000): open(W + '/own/owned/f%d' % i, 'w').write('x')
if NAME == 'master': SIZES = {x: v for x, v in SIZES.items() if not v[2]} # Windows stayed frozen with all these disks
for i, (x, v) in enumerate(SIZES.items()): disk(x, v[0], v[1], i + 1, v[2])
dm('WERR', W + '/WERR.raw', [(0, 300 * MB)]); dm('WERN', W + '/WERN.raw', [(0, 300 * MB)]); shutil.copyfile(W + '/USBD.raw', W + '/USBD.raw.new'); dm('USBD', W + '/USBD.raw', [(0, 150 * MB)])
FIXED = [x for x in SIZES if not x.startswith('USB')]
c = ['qemu-system-x86_64', '-enable-kvm', '-machine', 'pc', '-cpu', 'host,pmu=off', '-smp', '4', '-m', '6G', '-drive', 'if=ide,index=0,format=raw,file=%s/win.raw,cache=unsafe' % W, '-device', 'ich9-ahci,id=ahci0', '-device', 'ich9-ahci,id=ahci1', '-device', 'qemu-xhci,id=xhci',
     '-nic', 'none', '-vga', 'std', '-display', 'none', '-chardev', 'socket,id=ser,path=%s/ser,server=on,wait=off,logfile=%s/serial.log' % (W, OUT), '-serial', 'chardev:ser', '-monitor', 'unix:%s/mon,server,nowait' % W, '-rtc', 'base=localtime']
if os.path.exists(W + '/v.fd'): c += ['-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd', '-drive', 'if=pflash,format=raw,file=%s/v.fd' % W]
def back(x): return '/dev/mapper/' + x if x in TABLE else '%s/%s.raw' % (W, x)
for i, x in enumerate(FIXED): c += ['-drive', 'if=none,id=s%d,format=raw,file=%s,cache=%s,werror=report,rerror=report' % (i, back(x), 'none' if x in TABLE else 'unsafe'), '-device', 'ide-hd,bus=ahci%d.%d,drive=s%d,serial=%s' % (i // 6, i % 6, i, x)]
q = subprocess.Popen(c); time.sleep(3); assert q.poll() is None
ser = socket.socket(socket.AF_UNIX); ser.connect(W + '/ser'); threading.Thread(target=reader, daemon=True).start()
N = dict(mount=60, denied=200, volshare=500, files=150, absent=300, list=15, ea=150, links=100, unlink=100, slash=300, io=100, query=150)
TESTS = [('%s %s' % (op, x), simple, op, x, SIZES[x][3], n) for op, n in N.items() for x in ('EXT4', 'NTFS')]
if NAME != 'master': TESTS.append(('luks', luks, 'LUKS', 'K'))
TESTS += [('damaged ' + x, broken, x, SIZES[x][3]) for x in FIXED if x[0] == 'D']; TESTS += [('refused', refused, 'WERR', 'W'), ('kept', kept, 'EXT4', 'R'), ('clock', clock, 'EXT4', 'R'), ('held', held, 'OWNR', 'Q'), ]; PART = len(TESTS); TESTS += [('usb idle', usb, 'USB', 'U', 'idle'), ('usb busy', usb, 'USB', 'U', 'busy'), ('usb NTFS', usb, 'USBN', 'V', 'idle'), ('usb NTFS busy', usb, 'USBN', 'V', 'busy'), ('usb open', usb, 'USB', 'U', 'open'), ('usb damaged', usb, 'USBG', 'Y', 'damaged'), ('usb reset', usb, 'USBD', 'X', 'reset', 4, 2)]
if os.path.exists('sys/Ext2Srv.exe'): TESTS += [('service', service), ('manager', manager)]
TESTS.append(('usb refused', usb, 'USBD', 'X', 'refused', 34, 2)) # 70 removals
if NAME != 'master': TESTS.insert(-1, ('usb luks', usb, 'USBL', 'Z', 'luks'))
ONLY and 'part1' not in ONLY and 'part2' not in ONLY and TESTS.extend([('usb busy again', usb, 'USB', 'U', 'busy'), ('refused again', refused, 'WERR', 'W'), ('NTFS refuses', refused, 'WERN', 'P'), ('NTFS forced', forced, 'NTFS', 'N')]); PART += 1; TESTS.insert(4, ('owned OWNR', simple, 'owned', 'OWNR', 'Q', 400))
if ONLY == ['part1']: TESTS, ONLY = TESTS[:PART], []
if ONLY == ['part2']: TESTS, ONLY = TESTS[PART:], []
code = 0
try:
    for i in range(80):
        try: hello.get(timeout=30); break
        except queue.Empty:
            i % 4 or screen('boot-%02d' % i)
            if i in (18, 38, 58): say('no answer, started again'); mon('system_reset') # the first session sometimes stays at the welcome screen
    else: raise SystemExit('Windows did not start')
    time.sleep(10); do('ping'); snap('start')
    for x in ('NTFS',) if NAME == 'nodrv' else ('EXT4', 'NTFS', 'OWNR'): attach(x, SIZES[x][3])
    for t in TESTS:
        if ONLY and not any(o in t[0] for o in ONLY): continue
        if time.time() - T0 > 85 * 60: rec(t[0], 'NOT DONE, no time left'); continue
        scenario(*t)
except (SystemExit, queue.Empty, Hang) as e: say('END', repr(e)); code = 1
screen('end')
try:
    if not code: ps('Stop-Computer -Force', 20)
except Exception: pass
try: q.wait(90)
except subprocess.TimeoutExpired: q.kill()
json.dump(results, open(OUT + '/results.json', 'w'), indent=1); print('\n==== RESULTS', NAME); [print(a, ':', b) for a, b in results if b != 'finished']; sys.exit(code)
