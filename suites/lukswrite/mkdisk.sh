# mkdisk.sh DIR : disks with one encrypted partition for the writes of Windows. FILES.txt: sha256 of the files of Linux, in "linux" on each volume
D=$1; mkdir -p src/linux/big m; for i in $(seq 0 60); do head -c $((i*i*497)) /dev/urandom > "src/linux/file $i.bin"; done; head -c 20000001 /dev/urandom > src/linux/big/big.bin; for i in $(seq 300); do echo $i > "src/linux/n $i"; done
(cd src; find . -type f -printf '%P\0' | xargs -0 sha256sum) > FILES.txt; printf premier-mot1 > k1; : > INFO.txt
part() { local n=$1 t=$2 i; truncate -s $3 $D/$n.raw; if [ $t = 7 ]; then echo '2048,,7' | sfdisk -q $D/$n.raw; else printf 'label: gpt\n2048,,CA7D7CCB-63ED-4C53-861C-1742536059CC\n' | sfdisk -q $D/$n.raw; fi
  L=$(losetup -fP --show $D/$n.raw); P=${L}p1; for i in 1 2 3 4 5; do [ -b $P ] && break; sleep 1; done; }
# the header must be the same at the end: its size and its sha256
info() { local o=$(cryptsetup luksDump $P | grep -iE 'payload offset|^[[:space:]]*offset:' | head -1 | grep -oE '[0-9]+'); [ $o -lt 65536 ] && o=$((o*512)); echo "$1 $o $(head -c $o $P | sha256sum | cut -d' ' -f1)" >> INFO.txt; }
fill() { e2label $1 $2; mount $1 m || exit 1; cp -r src/. m/ || exit 1; umount m; }
# Partitions of type NTFS: with the one of Linux, the letter given by Set-Partition can stay on the disk once it is offline (go.ps1, control)
# name, partition type, size, mkfs, then options of luksFormat
mk() { local n=$1 fs=$4; part $1 $2 $3; shift 4; cryptsetup luksFormat -q --key-file k1 "$@" $P || exit 1
  if [ $n = SSDT ]; then cryptsetup open --key-file k1 --allow-discards --persistent $P t || exit 1; else cryptsetup open --key-file k1 $P t || exit 1; fi
  mkfs.$fs -q /dev/mapper/t || exit 1; fill /dev/mapper/t $n; if [ $n = WD ]; then debugfs -w -R 'set_inode_field "/linux/file 9.bin" links_count 7' /dev/mapper/t 2>/dev/null; e2fsck -fn /dev/mapper/t >/dev/null 2>&1; echo "WD e2fsck $?"; fi; sync
  cryptsetup close t || exit 1; info $n; losetup -d $L; }
PB="--pbkdf pbkdf2"
mk W1 7 400M ext4 --type luks2 --sector-size 512 $PB
mk W2 7 400M ext4 --type luks2 --sector-size 4096 --pbkdf-memory 262144
mk W3 7 400M ext3 --type luks1
mk WF 7 300M ext4 --type luks2 --sector-size 4096 $PB
mk WD 7 300M ext4 --type luks2 --sector-size 512 $PB
mk UW 7 400M ext4 --type luks2 --sector-size 4096 $PB
mk SSDT 7 700M ext4 --type luks2 $PB
mk SSDN 7 700M ext4 --type luks2 $PB
# the same work without LUKS, to compare
part PL 7 400M; mkfs.ext4 -q $P; fill $P PL; echo 'PL 0 -' >> INFO.txt; losetup -d $L
part UP 7 400M; mkfs.ext4 -q $P; fill $P UP; echo 'UP 0 -' >> INFO.txt; losetup -d $L
# LVM: root is in two pieces, around home
lvm_() { local n=$1 v=$2; part $n gpt 700M; cryptsetup luksFormat -q --key-file k1 --type luks2 --sector-size 4096 $PB $P && cryptsetup open --key-file k1 $P t || exit 1; pvcreate -qq -ff -y /dev/mapper/t; vgcreate -qq $v /dev/mapper/t || exit 1
  for x in root:100M swap:40M home:280M; do lvcreate -qq -y -W n -Z n -L ${x#*:} -n ${x%:*} $v || exit 1; done; lvextend -qq -L 260M $v/root; mkswap -q /dev/$v/swap; [ $n = WH ] && printf S1SUSPEND | dd of=/dev/$v/swap bs=1 seek=4086 conv=notrunc status=none
  head -c 30000000 /dev/urandom | dd of=/dev/$v/swap bs=1M seek=1 conv=notrunc status=none
  for x in root home; do mkfs.ext4 -q /dev/$v/$x || exit 1; fill /dev/$v/$x $x; done; sync; sha256sum < /dev/$v/swap | cut -d' ' -f1 > $n.swap; vgchange -an -qq $v; cryptsetup close t || exit 1; info $n; losetup -d $L; }
lvm_ WL lw-vg; lvm_ WH lh-vg; sha256sum < $D/WH.raw > WH.sum; cat INFO.txt; echo ok > made
