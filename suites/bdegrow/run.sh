#!/bin/bash
# study: what BitLocker does when a volume gets bigger or smaller, NTFS changed by Windows compared with ext4;
# vlog.sys writes down what the volume is asked for, the driver of the study what the file system is asked for
. $TOP/suites/vm.sh; D="N1 N2 E1 E2 E3 E4"
for d in $D; do truncate -s 702M $W/$d.raw; sgdisk -n1:2048:+300M -t1:0700 $W/$d.raw >/dev/null; done
FILES="$SYS/Ext2Fsd.sys $PK/next/uext.dll $PK/test.cer $PK/vlog.sys $TOP/suites/driver.ps1 $TOP/suites/vol.ps1"
eval "$(declare -f vm | sed 's#-vga std#-debugcon file:$W/dbg.log -global isa-debugcon.iobase=0xe9 -vga std#')"; vm 75 $D; R=$?
echo "===== REQUESTS"; tr -d '\r' <$W/dbg.log | grep -a -E ' FSCTL | RESULT |VOLUME-POINTERS|KERNEL-CALL' | grep -a -E 'System|fve|bde|svchost|WmiPrv' | uniq -c | cut -c1-150 | head -3000; exit $R
