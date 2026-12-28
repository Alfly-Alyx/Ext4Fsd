#!/bin/bash
DEBIAN_FRONTEND=noninteractive apt-get install -y mdadm lvm2 cryptsetup-bin linux-modules-extra-$(uname -r) >/dev/null 2>&1; modprobe -a raid0 raid1 raid456
. $TOP/suites/vm.sh; bash mkdisks.sh $W 2>&1 | sed 's/^/linux: /'
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1"; for f in uext.dll e2fsck.exe; do [ -f $SYS/$f ] && FILES="$FILES $SYS/$f"; done
echo "${1:-fixed}" > guest/mode.txt; T=40; [ "$1" = mirror ] && T=15
L="OLD12 OLD11 OLD10 OLD90 OLDLVM OLDLUKS1 OLDLUKS2 MIR10 MIR90 MIRLIVE STR10 NEW12 NEW10 NEW90"; [ -f $SYS/uext.dll ] && L="$L ONEGRP"; H() { dd if=$W/$1.raw bs=1M skip=1 count=60 status=none | md5sum; }
for s in $L; do [ -f $W/$s.raw ] || { echo "FAIL no disk $s"; exit 1; }; H $s > $s.md5; done
vm $T $L; R=$?
for s in $L; do [ "$(H $s)" = "$(cat $s.md5)" ] && x=unchanged || x=WRITTEN; e=unchanged; case $s in NEW*) e=WRITTEN;; esac; [ $x = $e ] && echo "OK   disk $s $x" || echo "FAIL disk $s $x"; done
exit $R
