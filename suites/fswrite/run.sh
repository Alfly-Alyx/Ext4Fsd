#!/bin/bash
. $TOP/suites/vm.sh; python3 disk.py make $W || exit 1
D="V2 V1 SMALL BLOCKS"; FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1"; vm 60 $D; r=$?
for s in $D; do python3 disk.py check $W $s || r=1; done; exit $r
