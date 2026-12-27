#!/bin/bash
. $TOP/suites/vm.sh; FILES="$SYS/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1"
for s in good:GOOD bad:BAD; do xz -dc ${s%:*}.raw.xz > $W/${s#*:}.raw; truncate -s 18M $W/${s#*:}.raw; done
vm 12 GOOD BAD; R=$?; dd if=$W/GOOD.raw of=$W/fs.img bs=1M skip=1 status=none; e2fsck -fn $W/fs.img | tail -2; exit $R
