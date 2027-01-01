# diff.py BEFORE OLD CARD... : what was written on each card that replaced OLD. A request that the disk driver of Windows sends again after
# the change can be there (NTFS: the same), nothing that is sent later
import sys
S = 4096; size = lambda n: '%d KiB' % (n * S // 1024)
for p in sys.argv[3:]:
    a, o, b = (open(x, 'rb') for x in (sys.argv[1], sys.argv[2], p)); runs = []; i = same = 0
    while 1:
        x, y, z = a.read(S), b.read(S), o.read(S)
        if not y: break
        if x != y:
            same += y == z
            if runs and runs[-1][1] == i: runs[-1][1] = i + 1
            else: runs.append([i, i + 1])
        i += 1
    print('linux: %s: %s written, %s as on the first card: %s' % (p.split('/')[-1], size(sum(e - s for s, e in runs)), size(same), ', '.join('%d+%s' % (s * S, size(e - s)) for s, e in runs[:40]) or 'nothing'))
