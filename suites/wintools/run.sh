#!/bin/bash
# Disk Management, diskpart, PowerShell and the optimization of Windows with a driver that says NTFS to some programs. Only a study: test/resize-study
. $TOP/suites/vm.sh; FILES="$SYS/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1"; bash mkdisks.sh; D="E1 E2 R1 R2 R3 F0 F1 F2 GE GR GA"
eval "$(declare -f vm | sed 's#-vga std#-debugcon file:$W/dbg.log -global isa-debugcon.iobase=0xe9 -vga std#')"; vm 70 $D; R=$?
echo "===== REQUESTS"; tr -d '\r' <$W/dbg.log | grep -a -v ' System ' | grep -a -E ' FSCTL | NAME |900f0|901b0|7c0d0' | cut -d' ' -f1- | sed 's/^\(..:..\):.. /\1 /' | uniq -c | cut -c1-150 | head -2500
bash $TOP/suites/resized/look.sh $D || R=1
for s in F0 F1 F2; do dd if=$W/$s.raw of=$W/p.img bs=1M skip=1 count=300 conv=sparse status=none; mkdir -p $W/m; mount -o loop,ro $W/p.img $W/m; filefrag $W/m/piece* 2>/dev/null | sed "s/^/$s after: /"; umount $W/m; done; exit $R
