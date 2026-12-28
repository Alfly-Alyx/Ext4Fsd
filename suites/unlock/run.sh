#!/bin/bash
. $TOP/suites/vm.sh; DEBIAN_FRONTEND=noninteractive apt-get install -y fscrypt >/dev/null || exit 1; bash mkdisk.sh $W 2>&1 | sed 's/^/linux: /'; [ -f $W/PLAIN.raw ] || exit 1
for s in KEYS PLAIN; do sha256sum < $W/$s.raw > $s.sum; done
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 KEYS.txt $SYS/extkey.dll"; vm 30 KEYS PLAIN; r=$?
for s in KEYS PLAIN; do [ "$(sha256sum < $W/$s.raw)" = "$(cat $s.sum)" ] && echo "OK   linux: $s not modified" || { echo "FAIL linux: $s was modified"; r=1; }; done; exit $r
