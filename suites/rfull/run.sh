#!/bin/bash
. $TOP/suites/vm.sh; FILES="$SYS/Ext2Fsd.sys $PK/test.cer $PK/resize2fs.exe $PK/e2fsck.exe $TOP/suites/driver.ps1 $TOP/suites/vol.ps1"; bash mkdisks.sh; D="G2 G3 G4 S2 S3 S4"
# QEMU keeps every write and flush of these disks in a log
eval "$(declare -f vm | sed 's#D="$D -drive if=none,id=d$i,format=raw,file=$W/$s.raw,cache=writeback$O -device#: >$W/$s.log; D="$D -blockdev driver=file,node-name=f$i,filename=$W/$s.raw -blockdev driver=raw,node-name=r$i,file=f$i -blockdev driver=file,node-name=l$i,filename=$W/$s.log -blockdev driver=blklogwrites,node-name=d$i,file=r$i,log=l$i,log-sector-size=512 -device#')"
declare -f vm | grep -q blklogwrites || { echo 'ERROR no log'; exit 1; }
vm 40 $D; R=$?; python3 -I $TOP/suites/rfull/cuts.py $D; C=$?; [ $R = 0 ] && [ $C = 0 ]
