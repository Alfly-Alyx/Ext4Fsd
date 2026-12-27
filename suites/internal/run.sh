#!/bin/bash
# run.sh full|loop : internal ext4, NTFS and FAT32 disks with several restarts (full), or removes letters again and again (loop)
. $TOP/suites/vm.sh; echo ${1/fixed/full} > $W/mode; bash mkdisks.sh $W || exit 1; echo
FILES="$DRV/Ext2Fsd.sys $SYS/Ext2Srv.exe $PK/test.cer $PK/redist/vcruntime140.dll $PK/redist/vcruntime140_1.dll $PK/redist/msvcp140.dll $W/mode"; vm 45 $(cat $W/list); R=$?
for s in $(grep ^E $W/list); do dd if=$W/$s.raw of=$W/fs.img bs=1M skip=1 count=64 status=none; e2fsck -fn $W/fs.img >$W/f 2>&1; echo "LINUX $s e2fsck $? $(tail -1 $W/f)"; done; exit $R
