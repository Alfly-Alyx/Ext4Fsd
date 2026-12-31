#!/bin/bash
# the areas of BitLocker belong to a file FVE2.* : counted at mount, and programs can't change this file; then ordinary exFAT volumes to ext
. $TOP/suites/vm.sh; FILES="$SYS/Ext2Fsd.sys $PK/bitl/uext.dll $PK/test.cer $TOP/suites/driver.ps1"
for s in P1 P2 P3 E1 E2 E3; do m=300; [ $s = P3 ] && m=600; truncate -s $((m+2))M $W/$s.raw; sgdisk -n1:2048:+${m}M -t1:0700 $W/$s.raw >/dev/null; done
EXTRA="-device usb-ehci,id=ehci"; for s in E2 E3; do EXTRA="$EXTRA -drive if=none,id=d$s,format=raw,file=$W/$s.raw,cache=writeback -device usb-storage,bus=ehci.0,drive=d$s,serial=$s,removable=on"; done
vm 50 P1 P2 P3 E1; R=$?
for s in E1 E2 E3; do L=$(losetup -fP --show $W/$s.raw); udevadm settle; sleep 1; e2fsck -fn ${L}p1 >$W/f 2>&1; r=$?; echo "LINUX $s e2fsck $r $(tail -1 $W/f)"; [ $r = 0 ] || { echo "FAIL $s e2fsck"; R=1; }; losetup -d $L; done
[ $R = 0 ]
