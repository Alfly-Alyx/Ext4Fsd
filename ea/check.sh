#!/bin/bash
# check.sh NAME IMAGE : the volume as Linux sees it
dd if=$2 of=/mnt/w/fs.img bs=1M skip=1 count=64 status=none; e2fsck -fn /mnt/w/fs.img > /mnt/w/fsck 2>&1; echo "e2fsck $1: $?"; head -40 /mnt/w/fsck
mkdir -p x; mount -o loop,ro /mnt/w/fs.img x || exit 1
ck() { [ "$2" = "$3" ] && echo "LINUX PASS $1" || echo "LINUX FAIL $1: '$2' instead of '$3'"; }
g() { getfattr -h --absolute-names --only-values -n $2 x/$1 2>&1; }; S=$(printf 'S%.0s' $(seq 1 300)); L=$(printf 'L%.0s' $(seq 1 400))
for f in plain long acl; do ck "$f trusted" "$(g linux/$f trusted.t)" "t $f"; ck "$f user.lin" "$(g linux/$f user.lin)" "l $f"; ck "$f user.win" "$(g linux/$f user.win)" w2; done
ck "long user.long" "$(g linux/long user.long)" $L; for f in acl over; do ck "$f acl" "$(getfacl -np x/linux/$f 2>/dev/null | grep -c ^user:1234)" 1; done
ck "over trusted" "$(g linux/over trusted.t)" "t over"; ck "over user.win" "$(g linux/over user.win)" w3; ck "over user.lin gone" "$(getfattr -d x/linux/over 2>/dev/null | grep -c user.lin)" 0
for f in share1 share2; do ck "$f trusted" "$(g linux/$f trusted.t)" same; ck "$f long" "$(g linux/$f user.long)" $S; done; ck "share1 win" "$(g linux/share1 user.win)" w2; ck "share2 has no win" "$(getfattr -d x/linux/share2 2>/dev/null | grep -c user.win)" 0
ck "one" "$(getfattr -d x/ea/one 2>/dev/null | grep -c '^user')" 1; ck "one E" "$(g ea/one user.E)" 7; ck "many" "$(g ea/many user.N1)" "$(printf 'a%.0s' $(seq 1 20))"
ck "name in another case" "$(g ea/case user.mixed) $(getfattr -d x/ea/case 2>/dev/null | grep -c "^user")" "2 1"
getfattr -d -m - x/ea/* x/linux/* 2>&1 | cut -c1-120; umount x
