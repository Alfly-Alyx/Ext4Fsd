#!/bin/bash
# Lock-BitLocker on a volume in use: NTFS (N1) compared with ext4 (L1), ext3 with 1 KB blocks (L2); the driver with log.c writes what the volume was asked for
. $TOP/suites/vm.sh; D="N1 L1 L2"; FILES="$SYS/Ext2Fsd.sys $SYS/uext.dll $PK/test.cer $TOP/suites/driver.ps1"
for d in $D; do truncate -s 402M $W/$d.raw; sgdisk -n1:2048:+400M -t1:0700 $W/$d.raw >/dev/null; done
eval "$(declare -f vm | sed 's#-vga std#-debugcon file:$W/dbg.log -global isa-debugcon.iobase=0xe9 -vga std#')"; vm 40 $D; R=$?
echo "===== REQUESTS"; tr -d '\r' <$W/dbg.log | grep -a -E 'fsctl|handles' | grep -a -v ' clean\| close' | uniq -c | cut -c1-230 | tail -2500; cp $W/dbg.log /tmp/dbg.txt; exit $R
