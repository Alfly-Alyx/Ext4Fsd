# mkdisk.sh DIR : disks with one LUKS2 partition that has logical volumes, as the installers of Ubuntu and Debian make them
# FILES.txt: sha256 of the files of each ext volume, VOLUMES.txt: name and sha256 of each whole ext volume
D=$1; mkdir -p src/big m; for i in $(seq 0 60); do head -c $((i*i*497)) /dev/urandom > "src/file $i.bin"; done
mkdir -p 'src/été/deep'; head -c 60000001 /dev/urandom > src/big/big.bin; echo hello > 'src/été/deep/à lire.txt'
(cd src; find . -type f -printf '%P\0' | xargs -0 sha256sum) > FILES.txt; : > VOLUMES.txt; printf premier-mot1 > k1
# partition of disk $1, encrypted unless $3 is plain: /dev/mapper/p$1 is the disk of LVM
new() { truncate -s $2 $D/$1.raw; printf 'label: gpt\n2048,,CA7D7CCB-63ED-4C53-861C-1742536059CC\n' | sfdisk -q $D/$1.raw; local l=$(losetup -fP --show $D/$1.raw) i; for i in 1 2 3 4 5; do [ -b ${l}p1 ] && break; sleep 1; done
  if [ "$3" = plain ]; then P=${l}p1; else cryptsetup luksFormat -q --key-file k1 --type luks2 --pbkdf-memory 262144 ${l}p1 && cryptsetup open --key-file k1 ${l}p1 p$1 || exit 1; P=/dev/mapper/p$1; fi; pvcreate -qq -ff -y $P || exit 1; }
# ext volume $2 of group $1, with files; and its hash once it isn't mounted any more
ext() { mkfs.$3 -q -L $2 /dev/$1/$2 || exit 1; mount /dev/$1/$2 m; cp -r src/. m/ || exit 1; umount m; sync; echo "$2 $3 $(sha256sum < /dev/$1/$2 | cut -d' ' -f1)" >> VOLUMES.txt; }
lv() { lvcreate -qq -y -W n -Z n -L $3 -n $2 $1 $4 || exit 1; }
# Ubuntu: a large root, and swap. The other names have a dash, that LVM doubles
new V1 700M; vgcreate -qq ubuntu-vg $P; lv ubuntu-vg ubuntu-lv 400M; lv ubuntu-vg swap_1 40M; mkswap -q /dev/ubuntu-vg/swap_1; ext ubuntu-vg ubuntu-lv ext4
# Debian: root made larger after home was created, so in two pieces, and the big file is on both
new V2 900M; vgcreate -qq debian-vg $P; lv debian-vg root 60M; lv debian-vg swap_1 40M; mkswap -q /dev/debian-vg/swap_1; lv debian-vg home 250M; lv debian-vg var 220M; lvextend -qq -L 240M /dev/debian-vg/root || exit 1; ext debian-vg root ext4; ext debian-vg home ext3; ext debian-vg var ext2
# on two disks: one volume is whole on the first, the other is on both. The second disk isn't given to Windows
new V3 500M; A=$P; new VB 300M; vgcreate -qq two-vg $A $P; lv two-vg here 250M $A; lv two-vg both 400M; ext two-vg here ext4; mkfs.ext4 -q /dev/two-vg/both
# nothing for this driver
new V4 700M; vgcreate -qq x-vg $P; lv x-vg data 400M; mkfs.xfs -q /dev/x-vg/data
# LVM that isn't encrypted: still refused
new V5 400M plain; vgcreate -qq plain-vg $P; lv plain-vg root 300M; mkfs.ext4 -q /dev/plain-vg/root
# a USB disk that is pulled out
new UV 500M; vgcreate -qq usb-vg $P; lv usb-vg usb 300M; ext usb-vg usb ext4
lvs --segments -o vg_name,lv_name,seg_type,seg_start_pe,seg_size_pe,devices; vgchange -an -qq; for p in V1 V2 V3 VB V4 UV; do cryptsetup close p$p || exit 1; done; losetup -D; cat VOLUMES.txt; rm $D/VB.raw; echo ok > made
