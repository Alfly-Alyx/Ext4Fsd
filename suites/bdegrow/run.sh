#!/bin/bash
# study: what BitLocker does when a volume gets bigger or smaller, NTFS changed by Windows compared with ext4;
# vlog.sys writes down what the volume is asked for
. $TOP/suites/vm.sh
for d in N1 N2 E1 E2; do truncate -s 702M $W/$d.raw; sgdisk -n1:2048:+300M -t1:0700 $W/$d.raw >/dev/null; done
FILES="$SYS/Ext2Fsd.sys $SYS/uext.dll $PK/test.cer $PK/vlog.sys $TOP/suites/driver.ps1 $TOP/suites/vol.ps1"; vm 60 N1 N2 E1 E2
