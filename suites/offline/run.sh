#!/bin/bash
# time to take a letter away and to put a disk offline: ext4 compared with NTFS
. $TOP/suites/vm.sh; FILES="$SYS/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1"
for s in EXT:83 NTFS:7; do n=${s%:*}; rm -f $W/$n.img; truncate -s 300M $W/$n.img; truncate -s 302M $W/$n.raw; echo "2048,614400,${s#*:}" | sfdisk -q $W/$n.raw
  [ $n = EXT ] && mke2fs -q -F -t ext4 -O ^metadata_csum_seed,^orphan_file $W/$n.img || mkntfs -q -F -Q -s 512 -p 2048 -H 255 -S 63 $W/$n.img; dd if=$W/$n.img of=$W/$n.raw bs=1M seek=1 conv=notrunc status=none; done
vm 40 EXT NTFS; R=$?; dd if=$W/EXT.raw of=$W/fs.img bs=1M skip=1 count=300 status=none; e2fsck -fn $W/fs.img | tail -1; exit $R
