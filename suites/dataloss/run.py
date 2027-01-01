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
def photo(serial, tag, files=()):
    """Copies the partition as it is on the disk now, and checks it with e2fsck and debugfs."""
    p = '%s/%s.%s.img' % (W, serial, tag); part('%s/%s.raw' % (W, serial), p); res = []
    with open(p, 'rb') as g: g.seek(1024 + 58); valid = g.read(1)[0] & 1
    if 'needs_recovery' in sh('dumpe2fs', '-h', p).stdout: res.append('journal-replayed(%d)' % sh('e2fsck', '-y', '-E', 'journal_only', p).returncode)   # as the next mount does
    r = sh('e2fsck', '-fn', p)
    if r.returncode: open('%s/%s.%s.fsck' % (OUT, serial, tag), 'w').write(r.stdout + r.stderr)
    for path, seed, n in files:
        if os.path.exists(W + '/x'): os.remove(W + '/x')
        sh('debugfs', '-R', 'dump /%s %s/x' % (path, W), p); got = open(W + '/x', 'rb').read() if os.path.exists(W + '/x') else None
        res.append(path + ('=absent' if got is None else '=ok' if got == data(seed, n) else '=wrong(%d bytes)' % len(got)))
    if r.returncode: subprocess.run(['xz', '-1', '-kc', p], stdout=open('%s/%s.%s.img.xz' % (OUT, serial, tag), 'wb'))
    os.remove(p); rec('photo %s %s' % (serial, tag), 'e2fsck=%d state=%s %s' % (r.returncode, 'clean' if valid else 'in-use', ' '.join(res)))
    if r.returncode and valid and NAME == 'mark' and serial != 'JBAD': rec('FAIL not marked', '%s %s' % (serial, tag))
def rec(what, value): say('##', what, ':', value); results.append((what, value))

# ---- virtual machine
def chunk(s):
    b = s.recv(4096)
    if not b: raise socket.timeout() # the machine has ended
    return b
def mon(cmd):
    s = socket.socket(socket.AF_UNIX); s.settimeout(10); s.connect(W + '/mon'); o = b''
    try:
        while not o.endswith(b'(qemu) '): o += chunk(s)
        s.sendall(cmd.encode() + b'\n'); o = b''
        while not o.endswith(b'(qemu) '): o += chunk(s)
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
def journal(serial, l): attach(serial, l); rec('write with a damaged journal', do('write', l + ':\\forbidden', 5, 5000, 'close')); rec('dismount ' + serial, do('dismount', l, t=90)); photo(serial, 'after')

usb = [('KEY4', 'E4'), ('KEY3', 'E3'), ('KEY2', 'E2'), ('RND4', 'E4'), ('RND3', 'E3'), ('RND2', 'E2'), ('BSY4', 'E4'), ('BSY3', 'E3'), ('BSY2', 'E2'), ('DIR4', 'E4'), ('DIR3', 'E3'), ('DIR2', 'E2')]
sata = [('FIX4', 'E4'), ('FIX3', 'E3'), ('LOAD4', 'E4'), ('LOAD3', 'E3'), ('JBAD', 'JB')]
for i, (s, m) in enumerate(usb + sata): disk(s, m, i + 1)
c = ['qemu-system-x86_64', '-enable-kvm', '-machine', 'pc', '-cpu', 'host,pmu=off', '-smp', '4', '-m', '6G', '-drive', 'if=ide,index=0,format=raw,file=%s/win.raw,cache=unsafe' % W, '-device', 'ich9-ahci,id=ahci', '-device', 'qemu-xhci,id=xhci',
     '-nic', 'none', '-vga', 'std', '-display', 'none', '-chardev', 'socket,id=ser,path=%s/ser,server=on,wait=off,logfile=%s/serial.log' % (W, OUT), '-serial', 'chardev:ser', '-monitor', 'unix:%s/mon,server,nowait' % W, '-rtc', 'base=localtime']
if os.path.exists(W + '/v.fd'): c += ['-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd', '-drive', 'if=pflash,format=raw,file=%s/v.fd' % W]
for i, (s, m) in enumerate(sata): c += ['-drive', 'if=none,id=s%d,format=raw,file=%s/%s.raw,cache=writeback' % (i, W, s), '-device', 'ide-hd,bus=ahci.%d,drive=s%d,serial=%s' % (i, i, s)]
q = subprocess.Popen(c); time.sleep(3); assert q.poll() is None
ser = socket.socket(socket.AF_UNIX); ser.connect(W + '/ser'); threading.Thread(target=reader, daemon=True).start()
code = 0
try:
    for i in range(80):
        try: hello.get(timeout=30); break
        except queue.Empty: i % 4 or screen('boot-%02d' % i)
    else: raise SystemExit('Windows did not start')
    time.sleep(10); do('ping')
    if NAME == 'pull':    # only this one, many times, until Windows hangs
        for i in range(30):
            disk('BSY2', 'E2', 9); scenario('unplug %d while writing BSY2' % (i + 1), busy, 'BSY2', 'W')
            if resets: break
        raise SystemExit('done')
    if NAME == 'pulls':    # the three file systems, many times, until Windows hangs or crashes
        for i in range(42):
            s, m, l = (('BSY3', 'E3', 'V'), ('BSY4', 'E4', 'U'), ('BSY2', 'E2', 'W'))[i % 3]; disk(s, m, 7 + i % 3); scenario('unplug %d while writing %s' % (i + 1, s), busy, s, l)
            if resets: raise SystemExit('Windows stopped')
        raise SystemExit('done')
    for s, l in (('FIX4', 'P'), ('FIX3', 'Q')): scenario('fixed ' + s, fixed, s, l)
    for s, l in (('KEY4', 'K'), ('KEY3', 'L'), ('KEY2', 'M')): scenario('key ' + s, key, s, l)
    scenario('damaged journal', journal, 'JBAD', 'J')
    scenario('repeated unplugs', rounds, [('RND4', 'R'), ('RND3', 'S'), ('RND2', 'T')], 6)
    for s, l in (('BSY4', 'U'), ('BSY3', 'V'), ('BSY2', 'W')): scenario('unplug while writing ' + s, busy, s, l)
    for s, l in (('DIR4', 'H'), ('DIR3', 'I'), ('DIR2', 'Y')): scenario('folders ' + s, folder, s, l)
    for s, l in (('LOAD4', 'N'), ('LOAD3', 'O')): scenario('load ' + s, load, s, l)
except (SystemExit, queue.Empty) as e: say('END', repr(e)); code = int(str(e) != 'done')
screen('end')
try: ps('Stop-Computer -Force', 20)
except Exception: pass
T1 = time.time()
try: q.wait(150); rec('Windows stopped after', '%d s' % (time.time() - T1))
except subprocess.TimeoutExpired: # a crash asked with the nmi writes the memory dump
    rec('FAIL Windows did not stop', NAME); code = 1; screen('stop'); mon('nmi'); time.sleep(150); screen('nmi')
    for x in 'stop', 'nmi': print('IMG', NAME + '-' + x, base64.b64encode(subprocess.run(['convert', '%s/screen-%s.png' % (OUT, x), 'jpg:-'], capture_output=True).stdout).decode())
    mon('quit'); time.sleep(3); q.kill()
json.dump(results, open(OUT + '/results.json', 'w'), indent=1); print('\n==== RESULTS', NAME); [print(a, ':', b) for a, b in results]; sys.exit(code or int(resets > 0))
