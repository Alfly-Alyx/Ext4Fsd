#!/bin/bash
# less than an hour: the evaluation of Windows 11 seems to stop after an hour
# ext volumes mounted and dismounted again and again, while other programs open them: disks online and offline,
# FSCTL_DISMOUNT_VOLUME, then ext4 formatted as NTFS or FAT32 and put back. Number of device objects of Windows.
. $TOP/suites/vm.sh; FILES="$SYS/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1"
mkdir -p $W/src/many; for i in $(seq 1 1500); do head -c 700 /dev/urandom > $W/src/many/rec_$i.264; done; head -c 1000000 /dev/urandom > $W/src/big; ln -s big $W/src/link2
for s in VPB1:ext3 VPB2:ext4 VPB3:ext4; do n=${s%:*}; truncate -s 127M $W/$n.img; truncate -s 128M $W/$n.raw; echo '2048,260096,7' | sfdisk -q $W/$n.raw
  mke2fs -q -F -t ${s#*:} -b 4096 -I 256 -O ^metadata_csum_seed,^orphan_file -d $W/src $W/$n.img || exit 1; dd if=$W/$n.img of=$W/$n.raw bs=1M seek=1 conv=notrunc status=none; done
vm 65 VPB1 VPB2 VPB3; R=$?
for n in VPB1 VPB2 VPB3; do dd if=$W/$n.raw of=$W/fs.img bs=1M skip=1 count=127 status=none; e2fsck -fn $W/fs.img >$W/l 2>&1; echo "e2fsck $n: $? $(tail -1 $W/l)"; done; exit $R
