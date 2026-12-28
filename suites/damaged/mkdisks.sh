# mkdisks.sh DIR : disks with one partition, some of them copied while Linux was using them
set -e; D=$1; mkdir -p $D s; cd s; mkdir -p src m; for i in $(seq 40); do head -c $((i*900)) /dev/urandom > src/f$i; done
fs() { n=$1; t=$2; shift 2; truncate -s 60M $n.img; mke2fs -q -F -t $t -L $n -d src "$@" $n.img; }
X="-O ^metadata_csum_seed,^orphan_file"
live() { mount -o loop $1.img m; cp -r src m/new; echo "bonjour ext" > m/hello.txt; sync; mkdir m/d2; echo x > m/d2/x; sync; [ -z "${2:-}" ] || { L=$(basename $(findmnt -no SOURCE m)); echo 1 > /sys/fs/ext4/$L/trigger_fs_error || true; sync; }; cp $1.img $1.live; umount m; mv $1.live $1.img; }
for n in CLEAN4 SBSUM GD JNL SET4 GUIOK; do fs $n ext4 $X; done; fs CLEAN2 ext2; fs CLEAN3 ext3
for n in LIVE4 LIVEERR GUILIVE; do fs $n ext4 $X; done; fs LIVE3 ext3; fs LIVE2 ext2; fs LIVENOJ ext4 -O ^has_journal,^metadata_csum_seed,^orphan_file; fs GUIBAD ext4 $X; fs GUI2 ext2; cp GUIBAD.img GUIPROP.img
for n in LIVE4 GUILIVE LIVE3 LIVE2 GUI2 LIVENOJ; do live $n; done; live LIVEERR err; 
fs ERR ext4 $X; debugfs -w -R 'ssv state 3' ERR.img 2>/dev/null
for n in GUIBAD GUIPROP; do debugfs -w -R 'ssv state 3' $n.img 2>/dev/null; debugfs -w -R 'sif /f7 links_count 9' $n.img 2>/dev/null; done
printf '\x01\x02\x03\x04' | dd of=SBSUM.img bs=1 seek=$((1024+1020)) conv=notrunc status=none
B=$(dumpe2fs GD.img 2>/dev/null | sed -n 's/.*Group descriptors at \([0-9]*\).*/\1/p' | head -1); S=$(dumpe2fs -h GD.img 2>/dev/null | sed -n 's/^Block size: *//p'); echo "GD: block $B of $S"; tr '\0' '\377' </dev/zero | dd of=GD.img bs=$S seek=$B count=1 conv=notrunc status=none
# found only when they are used: inode with a wrong checksum, bad directory entry. Found by the mount: wrong checksum of a group
for n in INO DIRB GSUM; do fs $n ext4 $X; done
read b o <<< $(debugfs -R 'imap /f7' INO.img 2>/dev/null | sed -n 's/.*located at block \([0-9]*\), offset \(0x[0-9a-f]*\).*/\1 \2/p'); echo "INO: inode at $b $o"; printf '\x12\x34' | dd of=INO.img bs=1 seek=$((b*4096+o+124)) conv=notrunc status=none
debugfs -w -R 'mkdir /d' DIRB.img 2>/dev/null; b=$(debugfs -R 'bmap /d 0' DIRB.img 2>/dev/null); echo "DIRB: directory at $b"; printf '\x03\x00' | dd of=DIRB.img bs=1 seek=$((b*4096+16)) conv=notrunc status=none
printf '\x12\x34' | dd of=GSUM.img bs=1 seek=$((4096+30)) conv=notrunc status=none
# damaged root directory: RI = the inode, RD = the content
fs RI4 ext4 $X; fs RI3 ext3; fs RI2 ext2; cp RI4.img RD4.img; cp RI3.img RD3.img; cp RI2.img RD2.img
for n in RI4 RI3 RI2; do S=$(dumpe2fs -h $n.img 2>/dev/null | sed -n 's/^Block size: *//p'); read b o <<< $(debugfs -R 'imap <2>' $n.img 2>/dev/null | sed -n 's/.*located at block \([0-9]*\), offset \(0x[0-9a-f]*\).*/\1 \2/p'); dd if=/dev/zero of=$n.img bs=1 count=128 seek=$((b*S+o)) conv=notrunc status=none; done
for n in RD4 RD3 RD2; do S=$(dumpe2fs -h $n.img 2>/dev/null | sed -n 's/^Block size: *//p'); b=$(debugfs -R 'bmap <2> 0' $n.img 2>/dev/null); dd if=/dev/zero of=$n.img bs=$S count=1 seek=$b conv=notrunc status=none; done
# damaged group descriptors, with copies in other groups. GDE4 and GDE2 can't be mounted
fs GDE4 ext4 -b 1024 $X; fs GDE2 ext2 -b 1024; for n in GDE4 GDE2; do b=$(dumpe2fs $n.img 2>/dev/null | sed -n 's/.*Group descriptors at \([0-9]*\).*/\1/p' | head -1); echo "$n: descriptors at $b"; head -c 1024 /dev/zero | tr '\0' '\377' | dd of=$n.img bs=1024 seek=$b conv=notrunc status=none; done
for n in INO DIRB GSUM GDE4 GDE2 RI4 RI3 RI2 RD4 RD3 RD2; do e2fsck -fn $n.img >/dev/null 2>&1 && echo "$n IS NOT DAMAGED" || echo "$n: e2fsck $?"; done
debugfs -w -R 'feature needs_recovery' JNL.img 2>/dev/null; B=$(debugfs -R 'bmap <8> 0' JNL.img 2>/dev/null); S=$(dumpe2fs -h JNL.img 2>/dev/null | sed -n 's/^Block size: *//p'); dd if=/dev/zero of=JNL.img bs=$S seek=$B count=1 conv=notrunc status=none
for n in FATOK FATBAD; do truncate -s 60M $n.img; mkfs.vfat -F 32 -s 1 -n $n $n.img >/dev/null; done
# FAT32: bit 27 of the second entry is clear when the volume was not dismounted, byte 65 of the boot sector is used by Windows and Linux too
r=$(od -An -tu2 -j14 -N2 FATBAD.img | tr -d ' '); f=$(od -An -tu4 -j36 -N4 FATBAD.img | tr -d ' '); for k in 0 1; do printf '\x07' | dd of=FATBAD.img bs=1 seek=$(((r+k*f)*512+7)) conv=notrunc status=none; done; printf '\x01' | dd of=FATBAD.img bs=1 seek=65 conv=notrunc status=none; cp FATBAD.img FATBAD2.img
for n in *.img; do n=${n%.img}; truncate -s 62M $D/$n.raw; echo '2048,122880,7' | sfdisk -q $D/$n.raw; dd if=$n.img of=$D/$n.raw bs=1M seek=1 conv=notrunc status=none
  case $n in FAT*) ;; *) echo "$n: $(dumpe2fs -h $n.img 2>/dev/null | grep '^Filesystem state\|^FS Error count' | tr -s ' ' | paste -sd' ') $(dumpe2fs -h $n.img 2>/dev/null | grep -o needs_recovery || true)";; esac; done
for n in FATOK FATBAD GUIOK GUIBAD; do cp $D/$n.raw $D/${n}3.raw; done
cp $D/GUIBAD.raw $D/VF4.raw; cp $D/GUIBAD.raw $D/VFIX.raw; cp $D/GUI2.raw $D/VF2.raw; cp $D/GUIBAD.raw $D/VFBOTH.raw; cp $D/GUI2.raw $D/VFBOTH2.raw
