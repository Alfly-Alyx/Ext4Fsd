#!/bin/bash
# Extend and shrink with diskpart and with the window of Disk Management, the service Ext2Srv running. Power cuts are replayed from the writes of Windows.
# "trace" (version study): the requests of Windows are printed at the end
. $TOP/suites/vm.sh; cp $TOP/suites/rfull/mkdisks.sh full.sh; bash full.sh; bash mkdisks.sh; L=" G2 G3 G4 S2 S3 S4 "; D="${L} GX SX OP OS NL LX MR"
FILES="$SYS/Ext2Fsd.sys $SYS/Ext2Fsd.inf $SYS/Ext2Srv.exe $SYS/Ext2Mgr.exe $SYS/uext.dll $SYS/vcruntime140.dll $SYS/vcruntime140_1.dll $SYS/mfc140.dll $PK/test.cer $PK/resize2fs.exe $PK/e2fsck.exe $TOP/suites/driver.ps1 $TOP/suites/vol.ps1 $TOP/suites/dialogs.ps1 $TOP/suites/place.ps1"
eval "$(declare -f vm | sed 's#D="$D -drive if=none,id=d$i,format=raw,file=$W/$s.raw,cache=writeback$O -device#: >$W/$s.log; D="$D -blockdev driver=file,node-name=f$i,filename=$W/$s.raw -blockdev driver=raw,node-name=r$i,file=f$i -blockdev driver=file,node-name=l$i,filename=$W/$s.log -blockdev driver=blklogwrites,node-name=d$i,file=r$i,log=l$i,log-sector-size=512 -device#; s#-vga std#-debugcon file:$W/dbg.log -global isa-debugcon.iobase=0xe9 -vga std#')"
declare -f vm | grep -q blklogwrites || { echo 'ERROR no log'; exit 1; }
vm 70 $D; R=$?
if [ "$1" = trace ]; then echo "===== REQUESTS"; tr -d '\r' <$W/dbg.log | grep -a -E '^..:..:.. (vds|svchost|mmc|diskpart|e2fsck|resize2fs|Ext2Srv)' | grep -a -E ' FSCTL | NAME|RESULT| 7c0d0 | 56c05c | 564058 | 2d9404 ' | sed 's/^\(..:..\):.. /\1 /; s/ pid [0-9]*$//' | uniq -c | cut -c1-120 | head -3000; fi
python3 -I $TOP/suites/rfull/cuts.py $L; [ $? = 0 ] || R=1; bash $TOP/suites/resized/look.sh $D || R=1; exit $R
