#!/bin/bash
. $TOP/suites/vm.sh; DEBIAN_FRONTEND=noninteractive apt-get install -y cryptsetup-bin lvm2 xfsprogs >/dev/null || exit 1; bash mkdisk.sh $W 2>&1 | sed 's/^/linux: /'; [ -f made ] || exit 1
D="V1 V2 V3 V4 V5 UV"; for s in $D; do sha256sum < $W/$s.raw > $s.sum; done
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 $TOP/suites/menu.ps1 $TOP/suites/luks/lib.ps1 FILES.txt VOLUMES.txt $SYS/extkey.dll"; vm 45 $D; r=$?
for s in $D; do [ "$(sha256sum < $W/$s.raw)" = "$(cat $s.sum)" ] && echo "OK   linux: $s not modified" || { echo "FAIL linux: $s was modified"; r=1; }; done; exit $r
