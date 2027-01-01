#!/bin/bash
# "Ext2Mgr /resize": the partition and its filesystem, with power cuts replayed from the writes of Windows
. $TOP/suites/vm.sh; cp $TOP/suites/rfull/mkdisks.sh full.sh; 
if [ "$1" = space ]; then   # only a filesystem that has not enough space for its new size
  L=" N1 N2 "; D=$L; W=${W:-/mnt/w}; mkdir -p $W; sed '/^# "Ext2Mgr/,$d' guest/go.ps1 >g; sed -n '/^# "Ext2Mgr/,/^\$pn = 1/p' guest/go.ps1 >>g; cat g space/go.ps1 >guest/go.ps1
  for s in $L; do truncate -s 402M $W/$s.raw; sgdisk -n1:2048:+60M -t1:0700 $W/$s.raw >/dev/null; xz -dc space/$s.img.xz | dd of=$W/$s.raw bs=1M seek=1 conv=notrunc,sparse iflag=fullblock status=none; cp --sparse=always $W/$s.raw $W/$s.start; done
else bash full.sh; bash mkdisks.sh; L=" G2 G3 G4 S2 S3 S4 "; D="${L} MB ML TS DM"; fi
FILES="$SYS/Ext2Fsd.sys $SYS/Ext2Fsd.inf $SYS/Ext2Srv.exe $SYS/Ext2Mgr.exe $SYS/uext.dll $SYS/vcruntime140.dll $SYS/vcruntime140_1.dll $SYS/mfc140.dll $PK/test.cer $PK/resize2fs.exe $PK/e2fsck.exe $TOP/suites/driver.ps1 $TOP/suites/vol.ps1 $TOP/suites/dialogs.ps1 $TOP/suites/place.ps1"
eval "$(declare -f vm | sed 's#D="$D -drive if=none,id=d$i,format=raw,file=$W/$s.raw,cache=writeback$O -device#: >$W/$s.log; D="$D -blockdev driver=file,node-name=f$i,filename=$W/$s.raw -blockdev driver=raw,node-name=r$i,file=f$i -blockdev driver=file,node-name=l$i,filename=$W/$s.log -blockdev driver=blklogwrites,node-name=d$i,file=r$i,log=l$i,log-sector-size=512 -device#')"
declare -f vm | grep -q blklogwrites || { echo 'ERROR no log'; exit 1; }
vm 60 $D; R=$?; python3 -I $TOP/suites/rfull/cuts.py $L; [ $? = 0 ] || R=1; bash look.sh $D || R=1; exit $R
