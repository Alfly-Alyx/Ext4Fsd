#!/bin/bash
# a partition that another program made smaller or bigger than the filesystem in it
. $TOP/suites/vm.sh; FILES="$SYS/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1"; [ -f $SYS/uext.dll ] && FILES="$FILES $SYS/uext.dll $SYS/e2fsck.exe"; bash mkdisks.sh
D="S2 S3 S4 S4J SC B4 B2"; vm 25 $D; R=$?
for s in $D; do [ "$(md5sum <$W/$s.raw)" = "$(cat $W/$s.md5)" ] && c=unchanged || c=CHANGED; echo "LINUX $s $c$([ $c = CHANGED ] && [ ${s#S} != $s ] && cmp -l $W/$s.raw $W/$s.start | awk '{b=int(($1-1)/512); if (b!=l) {n++; if (n<13) o=o" "b; l=b}} END {print ": "n" sectors:"o}')"; done
for s in B4 B2; do dd if=$W/$s.raw of=$W/fs.img bs=1M skip=1 count=400 conv=sparse status=none; truncate -s 400M $W/fs.img; e2fsck -fn $W/fs.img >/dev/null 2>&1; e=$?; m=$(mktemp -d); mount -o loop,ro $W/fs.img $m; echo "LINUX $s e2fsck $e, bad files $(cd $m; md5sum -c --quiet all.md5 2>/dev/null | wc -l), $(df -m --output=size $m | tail -1) MB"; umount $m; done
exit $R
