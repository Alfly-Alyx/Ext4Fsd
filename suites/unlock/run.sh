#!/bin/bash
MODE=$1; echo "$1" > guest/mode.txt; . $TOP/suites/vm.sh; DEBIAN_FRONTEND=noninteractive apt-get install -y fscrypt >/dev/null || exit 1; bash mkdisk.sh $W 2>&1 | sed 's/^/linux: /'; [ -f $W/PLAIN.raw ] || exit 1
# read-only volumes must stay as they are, "write" is for a driver that can write to them
same() { [ "$MODE" = write ] && { dd if=$W/$1.raw of=x.img bs=1M skip=1 conv=sparse status=none; e2fsck -fn x.img > x.log 2>&1 && echo "OK   linux: $1 e2fsck = 0" || { echo "FAIL linux: $1 e2fsck"; head -12 x.log; r=1; }; rm -f x.img; return; }
  [ "$(sha256sum < $W/$1.raw)" = "$(cat $1.sum)" ] && echo "OK   linux: $1 not modified" || { echo "FAIL linux: $1 was modified"; r=1; }; }
for s in KEYS PLAIN; do sha256sum < $W/$s.raw > $s.sum; done
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 KEYS.txt $SYS/extkey.dll"; vm 30 KEYS PLAIN; r=$?
for s in KEYS PLAIN; do same $s; done; exit $r
