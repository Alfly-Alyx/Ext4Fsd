#!/bin/bash
MODE=$1; echo "$1" > guest/mode.txt; . $TOP/suites/vm.sh; python3 mkdisk.py $W || exit 1; for s in V2 V1 SMALL; do sha256sum < $W/$s.raw > $s.sum; done
# read-only volumes must stay as they are, "write" is for a driver that can write to them
same() { [ "$MODE" = write ] && { dd if=$W/$1.raw of=x.img bs=1M skip=1 conv=sparse status=none; e2fsck -fn x.img > x.log 2>&1 && echo "OK   linux: $1 e2fsck = 0" || { echo "FAIL linux: $1 e2fsck"; head -12 x.log; r=1; }; rm -f x.img; return; }
  [ "$(sha256sum < $W/$1.raw)" = "$(cat $1.sum)" ] && echo "OK   linux: $1 not modified" || { echo "FAIL linux: $1 was modified"; r=1; }; }
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 V2.txt V1.txt SMALL.txt"; vm 40 V2 V1 SMALL; r=$?
for s in V2 V1 SMALL; do same $s; done; exit $r
