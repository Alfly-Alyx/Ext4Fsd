#!/bin/bash
. $TOP/suites/vm.sh; python3 mkdisk.py $W || exit 1; for s in CRYPT LIVE; do dumpe2fs -h <(dd if=$W/$s.raw bs=1M skip=1 status=none) 2>/dev/null | grep features; sha256sum < $W/$s.raw > $s.sum; done
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1"; vm 20 CRYPT LIVE; r=$?
for s in CRYPT LIVE; do [ "$(sha256sum < $W/$s.raw)" = "$(cat $s.sum)" ] && echo "OK   linux: $s not modified" || { echo "FAIL linux: $s was modified"; cp $W/$s.raw x.raw; r=1; dd if=x.raw of=x.img bs=1M skip=1 count=100 status=none; e2fsck -fn x.img | tail -5; }; done; exit $r
