#!/bin/bash
# files that grow by one block until ext2 and ext3 volumes with blocks of 1 KB are full: when the index block of a file is the
# last block of a group, the bitmap of the next group is in the same page (blue screen 0xE3 in Ext2ExpandBlock)
. $TOP/suites/vm.sh; FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1"
for s in I2 I3; do truncate -s 502M $W/$s.raw; sgdisk -n1:2048:+500M -t1:0700 $W/$s.raw >/dev/null; L=$(losetup -fP --show $W/$s.raw); udevadm settle; sleep 1; mkfs.ext${s#I} -q -F -b 1024 -N 60000 -L $s ${L}p1; losetup -d $L; done
M=60; [ "$1" = control ] && M=20   # control: a version without the correction, Windows is expected to stop
vm $M I2 I3; R=$?
for s in I2 I3; do L=$(losetup -fP --show $W/$s.raw); udevadm settle; sleep 1; [ $s = I3 ] && e2fsck -fp ${L}p1 >/dev/null 2>&1; e2fsck -fn ${L}p1 >$W/f 2>&1; r=$?; echo "LINUX $s e2fsck $r $(tail -1 $W/f)"; [ $r = 0 ] || { echo "FAIL $s e2fsck"; R=1; }
  # how many files have the index block at the end of a group and go on in the next one
  m=$(mktemp -d); mount -o ro ${L}p1 $m && { find $m/f -type f -printf 'stat <%i>\n' >$W/i; umount $m; }
  echo "LINUX $s files $(wc -l <$W/i), index block at the end of a group: $(debugfs -f $W/i ${L}p1 2>/dev/null | grep -o '(IND):[0-9]*' | cut -d: -f2 | awk '$1%8192==0' | wc -l)"; losetup -d $L; done
[ $R = 0 ]
