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
def make(serial, mb, ntfs, sig):
    p = W + '/fs'; mb <<= 20; SIZE[serial] = mb; open(p, 'wb').truncate(0); open(p, 'r+b').truncate(mb)
    ok(*(['mkntfs', '-F', '-Q', '-p', '2048', '-s', '512', '-H', '255', '-S', '63', p] if ntfs else ['mke2fs', '-q', '-F', '-m', '0', '-t', 'ext4', '-b', '4096', p]))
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
    if not f.upper().startswith('NTFS' if NTFS else 'EXT'): raise Exception('attach %s: file system %s' % (serial, f))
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
NTFS = 'ntfs' in NAME; END = 50 * 60
def loop():
    n = 0
    while time.time() - T1 < END:
        k = plug('KEY1', 'V'); say(ps("[IO.File]::WriteAllBytes('V:\\a.bin', (New-Object byte[] 3000000)); (Get-Item V:\\a.bin).Length")); do('dismount', 'V'); pull(k)
        t = time.time(); first = do('exists', 'V', t=60, quiet=True); wait_gone('V'); n += 1; say('cycle', n, 'after the unplug:', first, '%.1f s' % (time.time() - t)); COUNT[0] = n
        while time.time() - t < 1 + n % 3: do('exists', 'V', t=60, quiet=True)
COUNT = [0]
make('KEY1', 128, NTFS, 1)
c = ['qemu-system-x86_64', '-enable-kvm', '-machine', 'pc', '-cpu', 'host', '-smp', '4', '-m', '6G', '-drive', 'if=ide,index=0,format=raw,file=%s/win.raw,cache=unsafe' % W, '-device', 'ich9-ahci,id=ahci', '-device', 'qemu-xhci,id=xhci',
     '-nic', 'none', '-vga', 'std', '-display', 'none', '-chardev', 'socket,id=ser,path=%s/ser,server=on,wait=off,logfile=%s/serial.log' % (W, OUT), '-serial', 'chardev:ser', '-monitor', 'unix:%s/mon,server,nowait' % W, '-rtc', 'base=localtime']
if os.path.exists(W + '/v.fd'): c += ['-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd', '-drive', 'if=pflash,format=raw,file=%s/v.fd' % W]
c += ['-device', 'ich9-ahci,id=ahci2']
q = subprocess.Popen(c); time.sleep(3); assert q.poll() is None
ser = socket.socket(socket.AF_UNIX); ser.connect(W + '/ser'); threading.Thread(target=reader, daemon=True).start()
code = 0
try:
    for i in range(80):
        try: hello.get(timeout=30); break
        except queue.Empty: i % 4 or screen('boot-%02d' % i)
    else: raise SystemExit('Windows did not start')
    time.sleep(10); do('ping')
    T1 = time.time(); scenario('unplug after a dismount', loop); rec('cycles', COUNT[0])
except (SystemExit, queue.Empty) as e: say('END', repr(e)); code = 1
screen('end')
try: ps('Stop-Computer -Force', 20)
except Exception: pass
try: q.wait(90)
except subprocess.TimeoutExpired: mon('quit'); time.sleep(3); q.kill()
json.dump(results, open(OUT + '/results.json', 'w'), indent=1); print('\n==== RESULTS', NAME); [print(a, ':', b) for a, b in results]; sys.exit(code)
