#!/bin/bash
. $TOP/suites/vm.sh; FILES="$SYS/Ext2Fsd.sys $SYS/uext.dll $PK/test.cer $TOP/suites/driver.ps1"
for s in F2 F3 L2 NT; do truncate -s 302M $W/$s.raw; echo '2048,614400,7' | sfdisk -q $W/$s.raw; done
for s in F4 L3; do truncate -s 302M $W/$s.raw; sgdisk -n1:2048:+300M -t1:0700 $W/$s.raw >/dev/null; done
truncate -s 3074M $W/L4.raw; sgdisk -n1:2048:+3072M -t1:0700 $W/L4.raw >/dev/null
# the controller has 6 ports: NT is a separate start
cp -r guest guest.all; sed -i '/^On NT/d' guest/go.ps1; vm 25 F2 F3 F4 L2 L3 L4; R=$?
rm -r guest; mv guest.all guest; sed -i '/^foreach (\$c in/,/Off }$/d' guest/go.ps1; vm 15 NT; R2=$?
for s in F2 F3 F4 L2 L3 L4; do z=300; [ $s = L4 ] && z=3072; dd if=$W/$s.raw of=$W/fs.img bs=1M skip=1 count=$z conv=sparse status=none; e2fsck -fn $W/fs.img >$W/f 2>&1; echo "LINUX $s e2fsck $? $(blkid -o export $W/fs.img | grep '^TYPE\|^LABEL' | tr '\n' ' ')"
  m=$(mktemp -d); mount -o loop,ro $W/fs.img $m; echo "LINUX $s files $(ls $m/d | wc -l) $(cat $m/d/f150) $(stat -c %s $m/big)"; umount $m; done
[ $R = 0 ] && [ $R2 = 0 ]
