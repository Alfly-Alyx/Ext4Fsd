#!/bin/bash
# resizing ext4 inside LUKS volumes unlocked by the driver
. $TOP/suites/vm.sh; DEBIAN_FRONTEND=noninteractive apt-get install -y cryptsetup-bin >/dev/null || exit 1
mkdir -p src/linux m; for i in $(seq 0 60); do head -c $((i*i*497)) /dev/urandom > "src/linux/file $i.bin"; done; head -c 40000001 /dev/urandom > src/linux/big.bin; head -c 60M /dev/urandom >fill; (cd src; find . -type f -printf '%P\0' | xargs -0 sha256sum) > FILES.txt; printf premier-mot1 > k1
mk() { local n=$1; shift; truncate -s 702M $W/$n.raw; sgdisk -n1:2048:+300M -t1:0700 $W/$n.raw >/dev/null; L=$(losetup -fP --show $W/$n.raw); udevadm settle; sleep 1
  cryptsetup luksFormat -q --key-file k1 "$@" ${L}p1 && cryptsetup open --key-file k1 ${L}p1 t && mke2fs -q -F -t ext4 -O ^metadata_csum_seed,^orphan_file -L $n /dev/mapper/t || exit 1
  # "fill" goes away: the big file is far from the beginning and has to move when the volume gets smaller
  mount /dev/mapper/t m && cp fill m/ && fallocate -l 100M m/hole && sync && cp -r src/. m/ && sync && rm m/fill m/hole && umount m || exit 1; cryptsetup close t; losetup -d $L; }
mk R2 --type luks2 --sector-size 4096 --pbkdf pbkdf2; mk R1 --type luks1
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $PK/resize2fs.exe $PK/e2fsck.exe $SYS/extkey.dll $TOP/suites/driver.ps1 $TOP/suites/vol.ps1 $TOP/suites/menu.ps1 $TOP/suites/luks/lib.ps1 FILES.txt"; vm 40 R2 R1; r=$?
for n in R2 R1; do L=$(losetup -fP --show $W/$n.raw); udevadm settle; sleep 1; echo "LINUX $n partition $(($(blockdev --getsize64 ${L}p1)/1048576)) MB"
  if cryptsetup open --key-file k1 ${L}p1 t; then e2fsck -fn /dev/mapper/t >f 2>&1; e=$?; [ $e = 0 ] && echo "OK   LINUX $n e2fsck = 0" || { echo "FAIL LINUX $n e2fsck = $e"; tail -5 f; r=1; }
    mount -o ro /dev/mapper/t m && { b=$(cd m; sha256sum -c --quiet ../FILES.txt 2>&1 | wc -l); [ $b = 0 ] && echo "OK   LINUX $n files" || { echo "FAIL LINUX $n files: $b"; r=1; }; echo "LINUX $n filesystem $(df -m --output=size m | tail -1) MB, w.txt: $(cat m/w.txt)"; umount m; } || { echo "FAIL LINUX $n mount"; r=1; }; cryptsetup close t
  else echo "FAIL LINUX $n not opened"; r=1; fi; losetup -d $L; done; exit $r
