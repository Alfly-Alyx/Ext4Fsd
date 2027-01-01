#!/bin/bash
# check.sh image : state of the volume as seen by Linux
dd if=$1 of=/mnt/w/fs.img bs=1M skip=1 count=256 status=none; e2fsck -fn /mnt/w/fs.img > /mnt/w/fsck 2>&1; echo "e2fsck $?"; head -60 /mnt/w/fsck
mkdir -p x; mount -o loop,ro,noload /mnt/w/fs.img x 2>/dev/null || mount -o loop,ro /mnt/w/fs.img x || exit 1
ck() { [ "$2" = "$3" ] && echo "LINUX PASS $1" || echo "LINUX FAIL $1: '$2' instead of '$3'"; }
for i in 1 2 3 4; do ck "target f$i.txt kept" "$(cat x/del/f$i.txt 2>&1)" "file $i"; ck "l$i.txt deleted" "$(ls x/del | grep -c "^l$i.txt")" 0; done
for i in 1 2 3 4; do ck "target d$i kept" "$(ls -d x/del/d$i 2>&1)" x/del/d$i; ck "ld$i deleted" "$(ls x/del | grep -c "^ld$i\$")" 0; done
for i in 2 3 4; do ck "d$i/keep.txt" "$(cat x/del/d$i/keep.txt 2>&1)" keep; done; ck "dead link deleted" "$(ls x/del | grep -c dead)" 0
ck "moved link" "$(readlink x/TestLink)" TestFile; ck "moved link gone from source" "$(ls x/Test | grep -c TestLink)" 0
ck "far link" "$(readlink x/mv/farlink)" ../Test/far.txt; ck "far link read" "$(cat x/mv/farlink 2>&1)" far
ck "moved dir link" "$(readlink x/mv/dst/dirlink)" ../mvtarget; ck "moved dir link 2" "$(readlink x/dirlink2)" ../mvtarget
ck "mvtarget .." "$(ls -id x/mvtarget/.. | cut -d' ' -f1)" 2; ck "mvtarget/t.txt" "$(cat x/mvtarget/t.txt 2>&1)" t
ck "rewritten link" "$(readlink x/slash/link)" a/b/x.txt; P=$(printf 'dir%.0s/' $(seq 1 25)); ck "long link" "$(readlink x/slash/longlink)" ${P}y.txt
ck "link with attributes" "$(readlink x/slash/ealink)" ea.txt; ck "long link deleted" "$(ls x/slash | grep -c longdel)" 0; ck "long target kept" "$(cat x/slash/${P}y.txt 2>&1)" long
ck "mklink" "$(readlink x/mk/a.lnk)" ../big.bin; ck "mklink /d" "$(readlink x/mk/d.lnk)" ../usr/lib32
ck "absolute file link" "$(readlink x/abs/f)" ../big.bin; ck "absolute dir link" "$(readlink x/abs/sub/d)" ../../usr/lib32; ck "junction" "$(readlink x/abs/j)" ../usr/lib32; ck "junction read" "$(cat x/abs/j/libc.so 2>&1)" c32
ck "link from the root" "$(readlink x/abs/root)" ../TestFile; ck "junction to the root" "$(readlink x/abs/sub/top)" ../..; ck "accents" "$(cat "x/abs/l é" 2>&1)" accent; ck "real tree kept" "$(cat x/cmp/real/keep.txt x/cmp/real/sub/deep.txt 2>&1)" keepdeep
ck "hard link count" "$(stat -c %h x/lh/y 2>&1)" 2; ck "hard link content" "$(cat x/lh/in/z 2>&1)" "linux windows"; ck "symlink count" "$(stat -c %h x/lh/s2 2>&1)" 1; ck "first name gone" "$(ls x/lh | grep -c '^x$')" 0
ck "windows hard links" "$(stat -c %h x/hl/g.txt 2>&1) $([ x/hl/f.txt -ef x/hl/g.txt ] && echo same)" "2 same"
ck "moved directory" "$(ls x/cmp/md2/d 2>&1)" z.txt
T="../$(printf 'B%.0s' $(seq 1 80))/t.txt"; for i in $(seq 1 12); do ck "long link n$i" "$(readlink x/long/k/n$i) $(cat x/long/k/n$i 2>&1)" "$T target B"; done; for i in 58 59 60 61 200; do ck "link of $i characters" "$(readlink x/long/k/s$i)" "$(printf 'C%.0s' $(seq 1 $i))"; done; ck 'links invalid for e2fsck' "$(grep -c 'is invalid' /mnt/w/fsck)" 0
ck "read-only modes" "$(cd x/perm; stat -c %n:%a f* | tr '\n' ' ')" "f444:444 f464:464 f555:755 f644:644 f755:755 "; w=$(stat -c %a x/perm/win x/perm/wd | tr '\n' ' '); ck "attribute set by Windows, $w" "$((0$(echo $w | cut -d' ' -f1) & 0200)) $((0$(echo $w | cut -d' ' -f2) & 0200))" "0 128"
find x -type l -printf '%P -> %l\n' | grep -F '\' && echo "LINUX FAIL backslash in a link"
ls -laR x/hl x/lh; ls -la x x/abs x/cmp/tree x/del x/mv x/mv/dst x/slash x/mk x/sw x/late; umount x
