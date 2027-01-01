#!/bin/bash
# mktree.sh image label mkfs-options... : volume with every symlink case of the suite
I=$1; N=$2; shift 2
truncate -s 258M $I; echo '2048,524288,7' | sfdisk -q $I
L=$(losetup -f --show -o 1048576 --sizelimit $((256<<20)) $I); mkfs.ext4 -q -F -L $N "$@" $L
M=$(mktemp -d); mount $L $M; cd $M
w() { mkdir -p $(dirname $1); printf '%s' "$2" > $1; }
# issue 18: merged /usr of Ubuntu
for d in bin sbin lib lib32 lib64 libx32; do mkdir -p usr/$d; ln -s usr/$d $d; ln -s /usr/$d abs-$d; done
for i in $(seq 1 1500); do w usr/bin/prog$i $i; done; for i in $(seq 1 400); do w usr/sbin/s$i $i; done
for i in $(seq 1 150); do mkdir usr/lib/pkg$i; done; mkdir -p usr/lib/x86_64-linux-gnu etc/alternatives
w usr/lib/x86_64-linux-gnu/ld.so ld; w usr/lib32/libc.so c32; w usr/libx32/libc.so cx32
ln -s ../lib/x86_64-linux-gnu/ld.so usr/lib64/ld-linux-x86-64.so.2
ln -s . usr/bin/X11; w usr/bin/mawk mawk; ln -s /usr/bin/mawk etc/alternatives/awk; ln -s /etc/alternatives/awk usr/bin/awk
# issue 98: delete
for i in 1 2 3 4; do w del/f$i.txt "file $i"; ln -s f$i.txt del/l$i.txt; done
for i in 1 2 3 4; do mkdir del/d$i; ln -s d$i del/ld$i; done; w del/d2/keep.txt keep; w del/d3/keep.txt keep; w del/d4/keep.txt keep
ln -s nowhere del/dead
# issue 98: move
w Test/TestFile "in Test"; w TestFile "in root"; ln -s TestFile Test/TestLink
w Test/far.txt far; ln -s ../Test/far.txt Test/farlink
mkdir -p mv/dst mvtarget/inner; w mvtarget/t.txt t; ln -s ../mvtarget mv/dirlink; ln -s ../mvtarget mv/dirlink2
# content of a link whose inode is saved again by Windows
w slash/a/b/x.txt deep; ln -s a/b/x.txt slash/link
P=$(printf 'dir%.0s/' $(seq 1 25)); mkdir -p slash/$P; w slash/${P}y.txt long; ln -s ${P}y.txt slash/longlink; ln -s ${P}y.txt slash/longdel
w slash/ea.txt ea; ln -s ea.txt slash/ealink; setfattr -h -n trusted.big -v $(head -c 300 /dev/zero | tr '\0' v) slash/ealink
# target that appears later or is replaced
mkdir late; ln -s later.txt late/link; w sw/cfg old; ln -s cfg sw/link
# issue 51
head -c 5000000 /dev/zero > big.bin; ln -s big.bin biglink; mkdir mk loop; ln -s b loop/a; ln -s a loop/b; ln -s c/x loop/c
w lh/x linux; mkdir lh/in; ln lh/x lh/y; ln lh/x lh/in/z; ln -s y lh/s1; ln -P lh/s1 lh/s2
mkdir -p perm/d555; for m in 444 644 555 755 464; do w perm/f$m $m; chmod $m perm/f$m; done; chmod 555 perm/d555
cd /; stat -c '%n blocks %b size %s' $M/slash/*link; umount $M; e2fsck -fn $L | tail -1; losetup -d $L
