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
# partitions of type Linux, formatted by VolFormat, then replugged. The build has VolFormat if its ONLY names volformat.
R3=0; if [ -f $PK/VolFormat.exe ]; then
  for s in UMBR UGPT UNEW; do truncate -s 302M $W/$s.raw; done; echo '2048,614400,83' | sfdisk -q $W/UMBR.raw
  for s in UGPT UNEW; do sgdisk -n1:2048:+300M -t1:8300 $W/$s.raw >/dev/null; done
  for s in UMBR UGPT; do truncate -s 300M $W/o.img; mke2fs -q -F -t ext3 -L OLD${s#U} $W/o.img; dd if=$W/o.img of=$W/$s.raw bs=1M seek=1 conv=notrunc,sparse status=none; rm $W/o.img; done
  rm -r guest; mv replug guest; FILES="$(ls $SYS/* | grep -v 'pdb$\|commit.txt$') $PK/test.cer $PK/VolFormat.exe $TOP/suites/dialogs.ps1 $TOP/suites/place.ps1"; vm 25 UMBR UGPT UNEW; R3=$?
  for s in UMBR UGPT UNEW; do dd if=$W/$s.raw of=$W/fs.img bs=1M skip=1 count=300 conv=sparse status=none; e2fsck -fn $W/fs.img >$W/f 2>&1; echo "LINUX $s e2fsck $? $(blkid -o export $W/fs.img | grep '^TYPE\|^LABEL' | tr '\n' ' ') $(debugfs -R 'cat kept.txt' $W/fs.img 2>/dev/null)"; done
else echo "no VolFormat in this build, replug not tested"; fi
[ $R = 0 ] && [ $R2 = 0 ] && [ $R3 = 0 ]
