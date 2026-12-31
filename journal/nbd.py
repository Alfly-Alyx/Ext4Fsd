#!/usr/bin/env python3
"""A disk for QEMU (NBD) with a write cache that can be lost: refuse() forgets what was not flushed, then refuses writes and
flushes until accept(). It keeps a log of the accepted writes in the format of blklogwrites, for cuts.py; flag 256 = cache lost."""
import os, socket, struct, threading
class Disk:
    def __init__(self, path, log, port):
        self.f = open(path, 'r+b'); self.size = os.path.getsize(path); self.log = open(log, 'w+b'); self.n = 0; self.pos = 512; self.undo = []; self.off = False; self.lock = threading.Lock(); self.refused = [0, 0]; self.lost = 0
        self.head(); s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(('127.0.0.1', port)); s.listen(1); self.port = s.getsockname()[1]; threading.Thread(target=self.serve, args=(s,), daemon=True).start()
    def head(self): self.log.seek(0); self.log.write(struct.pack('<QQQL', 0x6a736677736872, 1, self.n, 512).ljust(512, b'\0')); self.log.flush()
    def entry(self, off, d, fl):
        self.log.seek(self.pos); self.log.write(struct.pack('<QQQQ', off // 512, len(d) // 512, fl, 0).ljust(512, b'\0') + d); self.pos += 512 + len(d); self.n += 1; self.head()
    def write(self, off, d, fua):
        with self.lock:
            if self.off: self.refused[0] += 1; return 5
            self.f.seek(off); old = self.f.read(len(d)); self.f.seek(off); self.f.write(d)
            if fua: self.undo = [(o, x) for o, x in self.undo if o + len(x) <= off or o >= off + len(d)] + [y for o, x in self.undo for y in ((o, x[:max(0, off - o)]), (off + len(d), x[max(0, off + len(d) - o):])) if y[1] and not (o + len(x) <= off or o >= off + len(d))]
            else: self.undo.append((off, old))
            self.entry(off, d, 2 if fua else 0); return 0
    def flush(self):
        with self.lock:
            if self.off: self.refused[1] += 1; return 5
            self.f.flush(); self.undo = []; self.entry(0, b'', 1); return 0
    def refuse(self):
        with self.lock:
            for o, x in reversed(self.undo): self.f.seek(o); self.f.write(x)
            self.f.flush(); self.lost += len(self.undo); self.undo = []; self.entry(0, b'', 256); self.off = True
    def accept(self): self.off = False
    def serve(self, s):
        while True: c, _ = s.accept(); threading.Thread(target=self.client, args=(c,), daemon=True).start()
    def client(self, c):
        r = c.makefile('rb'); c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1); c.sendall(b'NBDMAGICIHAVEOPT' + struct.pack('>H', 3)); r.read(4)
        while True:
            h = r.read(16)
            if len(h) < 16: return
            _, o, n = struct.unpack('>8sLL', h); r.read(n); rep = lambda t, d=b'': c.sendall(struct.pack('>QLLL', 0x3e889045565a9, o, t, len(d)) + d)
            if o in (6, 7): rep(3, struct.pack('>HQH', 0, self.size, 13)); rep(1)
            elif o == 2: rep(1); return
            else: rep(0x80000001)
            if o == 7: break
        while True:
            h = r.read(28)
            if len(h) < 28: return
            m, fl, t, k, off, n = struct.unpack('>LHHQQL', h); assert m == 0x25609513; d = b''; e = 0
            if t == 0:
                with self.lock: self.f.seek(off); d = self.f.read(n)
            elif t == 1: e = self.write(off, r.read(n), fl & 1)
            elif t == 2: return
            elif t == 3: e = self.flush()
            else: e = 22
            c.sendall(struct.pack('>LLQ', 0x67446698, e, k) + d)
