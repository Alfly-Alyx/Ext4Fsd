#!/bin/bash
. $TOP/suites/vm.sh; DEBIAN_FRONTEND=noninteractive apt-get install -y cryptsetup-bin xfsprogs >/dev/null || exit 1; bash mkdisk.sh $W 2>&1 | sed 's/^/linux: /'; [ -f $W/LC.raw ] || exit 1
D="L1 L2 L3 LX LC"; for s in $D; do sha256sum < $W/$s.raw > $s.sum; done
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 $TOP/suites/menu.ps1 FILES.txt $TOP/suites/luks/lib.ps1 $SYS/extkey.dll"; vm 45 $D; r=$?
for s in LX LC; do [ "$(sha256sum < $W/$s.raw)" = "$(cat $s.sum)" ] && echo "OK   linux: $s not modified" || { echo "FAIL linux: $s was modified"; r=1; }; done
fsck() { e2fsck -fn $1 >fsck.txt 2>&1 && echo "OK   linux: $2 e2fsck" || { echo "FAIL linux: $2 e2fsck"; head -20 fsck.txt; r=1; }; }
for s in L1 L2 L3; do l=$(losetup -fP --show $W/$s.raw); udevadm settle; cryptsetup open --key-file k1 ${l}p1 t && fsck /dev/mapper/t $s; cryptsetup close t; losetup -d $l; done; exit $r
