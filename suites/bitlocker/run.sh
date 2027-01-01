#!/bin/bash
# run.sh [fixed|other|control|defrag|trim] : two halves, because the trial of Windows stops after an hour; ext in unlocked BitLocker volumes; control: with a version that doesn't know BitLocker, only one disk
DEBIAN_FRONTEND=noninteractive apt-get install -y cryptsetup-bin >/dev/null || exit 1
. $TOP/suites/vm.sh; U=$SYS/uext.dll; X=; [ "$1" = defrag ] && { X=$SYS/Ext2Defrag.exe; touch guest/defrag.txt; }
FILES="$DRV/Ext2Fsd.sys $U $X $PK/test.cer $TOP/suites/driver.ps1"
disk() { truncate -s $(($3+2))M $W/$1.raw; if [ $2 = gpt ]; then sgdisk -n1:2048:+$3M -t1:0700 $W/$1.raw >/dev/null; else echo "2048,$(($3*2048)),7" | sfdisk -q $W/$1.raw; fi; }
disk B1 gpt 300; D="B1"
if [ "$1" = trim ]; then touch guest/trim.txt; FILES="$FILES $TOP/suites/vol.ps1"; for s in SSDN SSD4 SSD3; do disk $s gpt 700; done; disk GROW gpt 400; truncate -s 702M $W/GROW.raw; sgdisk -e $W/GROW.raw >/dev/null; D="SSDN SSD4 SSD3 GROW"; elif [ "$1" = control ]; then touch guest/control.txt; elif [ "$1" = defrag ]; then disk B3 gpt 1500; D="B1 B3"; else
  disk B2 mbr 420; disk B3 gpt 1500; disk B4 gpt 700; disk B5 mbr 600; disk G1 mbr 400; disk G2 gpt 700; disk G3 mbr 1500; D="B1 B2 B3 B4 B5 G1 G2 G3"
  truncate -s 402M $W/K4.raw; L=$(losetup -fP --show -b 4096 $W/K4.raw); sgdisk -n1:256:+400M -t1:0700 $L >/dev/null; losetup -d $L
  for s in T1 T2; do disk $s mbr 400; done
  EXTRA="-device usb-ehci,id=ehci -drive if=none,id=dk,format=raw,file=$W/K4.raw,cache=writeback -device nvme,drive=dk,serial=K4,logical_block_size=4096,physical_block_size=4096"
  for s in T1 T2; do EXTRA="$EXTRA -drive if=none,id=d$s,format=raw,file=$W/$s.raw,cache=writeback -device usb-storage,bus=ehci.0,drive=d$s,serial=$s,removable=on"; done
fi
case $1 in fixed) D="B1 B3 B4 B5 B2";; other) D="G1 G3 G2";; esac; echo "$D K4 T1 T2" > guest/only.txt; [ "$1" = other ] || echo "$D" > guest/only.txt
vm 58 $D; R=$?; D=${D/SSDN /}; [ "$1" != other ] || D="$D K4 T1 T2"
for s in $D; do S=512; [ $s = K4 ] && S=4096; z=$(sfdisk -J $W/$s.raw 2>/dev/null | grep -c start); L=$(losetup -fP --show -b $S $W/$s.raw); udevadm settle; sleep 1
  if printf 'Test-1234-abcd' | cryptsetup open --type bitlk --key-file - ${L}p1 bl; then
    e2fsck -fn /dev/mapper/bl >$W/f 2>&1; echo "LINUX $s e2fsck $? $(tail -1 $W/f)"; debugfs -R 'stat <1>' /dev/mapper/bl 2>/dev/null | sed -n '/BLOCKS/,$p' | cut -c1-300
    m=$(mktemp -d); mount -o ro /dev/mapper/bl $m && df $m | tail -1 && { (cd $m; sha256sum -c --quiet sums >$W/f 2>&1); echo "LINUX $s files $(wc -l < $m/sums), damaged $(grep -c FAILED$ $W/f)"; umount $m; }
    cryptsetup close bl; else echo "LINUX $s not opened"; fi; losetup -d $L; done
[ $R = 0 ]
