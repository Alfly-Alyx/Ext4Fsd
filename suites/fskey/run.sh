#!/bin/bash
. $TOP/suites/vm.sh; python3 mkdisk.py $W || exit 1; for s in V2 V1 SMALL; do sha256sum < $W/$s.raw > $s.sum; done
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 V2.txt V1.txt SMALL.txt"; vm 40 V2 V1 SMALL; r=$?
for s in V2 V1 SMALL; do [ "$(sha256sum < $W/$s.raw)" = "$(cat $s.sum)" ] && echo "OK   linux: $s not modified" || { echo "FAIL linux: $s was modified"; r=1; }; done; exit $r
