# acks.py LOG NAME DIR MAIN : files that Windows announced as written, and that aren't in DIR. MAIN: a loss after a flush is a failure
import re, sys
log, name, d, main = sys.argv[1:]; bad = 0; text = open(log, encoding='utf-8', errors='replace').read()
def good(i):
    b = bytearray(50000)
    for j in range(100): b[j*500:j*500+4] = bytes((i & 255, i >> 8, j, 77))
    try: return open('%s/p%d.bin' % (d, i), 'rb').read() == bytes(b)
    except OSError: return False
for kind in ('flush', 'close'):
    m = re.search(r'ACK %s %s ([\d ]+)' % (name, kind), text); n = [int(x) for x in m[1].split()] if m else []; lost = [i for i in n if not good(i)]
    f = kind == 'flush' and (lost or not n); bad |= bool(f and main == '1')
    print('%s linux: %s, announced as written (%s): %d, lost: %d %s' % ('FAIL' if f and main == '1' else 'NTFS' if main != '1' else 'OK  ' if kind == 'flush' else 'INFO', name, kind, len(n), len(lost), lost[:12]))
sys.exit(bad)
