# trace.py LOG : the writes after each change of card. When the disk answers "the media was changed" (06/28) to a write, and the same
# write comes again at once, the disk driver of Windows sends it again by itself: this driver never repeats a write
import re, sys
cmds, tags, last, n = [], {}, None, 0     # [time, lba, size, answer]
for l in open(sys.argv[1], errors='replace'):
    m = re.match(r'\d+@([\d.]+):(\w+) .*?\btag (?:0x)?(\w+)', l) or re.match(r'\d+@([\d.]+):(\w+) (.*)', l)
    if not m: continue
    t, e = float(m[1]), m[2]
    if e == 'scsi_req_parsed': last = ['parsed', t, int(re.search(r'command (\d+)', l)[1]), None, int(re.search(r'length (\d+)', l)[1]), 'ok']; cmds.append(last)
    elif e == 'scsi_req_parsed_lba' and last: last[3] = int(re.search(r'lba (\d+)', l)[1])
    elif e == 'scsi_req_build_sense' and last: last[5] = '/'.join(x[2:] for x in re.search(r'key (\w+) asc (\w+) ascq (\w+)', l).groups())
W = (10, 42, 138, 170); changes = [i for i, c in enumerate(cmds) if c[5].startswith('06/28')]
print('linux: trace: %d requests, %d changes of card' % (len(cmds), len(changes)))
for k, i in enumerate(changes):
    c = cmds[i]; end = changes[k + 1] if k + 1 < len(changes) else len(cmds); w = [x for x in cmds[i + 1:end] if x[2] in W]
    print('linux: change %d: answered to command %d, block %s, %d bytes; then %d writes, %d of them the same one' % (k, c[2], c[3], c[4], len(w), sum(x[3] == c[3] and c[2] in W for x in w)))
    for x in [y for y in cmds[max(0, i - 4):i]] + [y for y in cmds[i + 1:end]][:12] + w[:12]: print('linux:   %+9.1f ms  command %d, block %s, %d bytes: %s' % ((x[1] - c[1]) * 1000, x[2], x[3], x[4], x[5]))
