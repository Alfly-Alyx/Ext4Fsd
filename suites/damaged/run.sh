#!/bin/bash
. $TOP/suites/vm.sh; bash mkdisks.sh $W 2>&1 | sed 's/^/linux: /'; echo "$1" > guest/mode.txt
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 $TOP/suites/dialogs.ps1"; for f in uext.dll e2fsck.exe Ext2Srv.exe; do [ -f $SYS/$f ] && FILES="$FILES $SYS/$f"; done
[ "$1" = gui6 ] && FILES="$FILES $PK/redist/vcruntime140.dll $PK/redist/vcruntime140_1.dll $PK/redist/msvcp140.dll"
if [ "${1%[23456]}" = gui ]; then L=; export EXTRA="-device qemu-xhci,id=xhci"; else L="CLEAN2 CLEAN3 CLEAN4 LIVE2 LIVE3 LIVE4 LIVENOJ LIVEERR ERR SBSUM JNL INO DIRB GSUM RI4 RI3 RI2 RD4 RD3 RD2 SET4 GDE4 GDE2 GD"; [ "$1" = nogd ] && L="${L% GDE4*}"; fi
[ "${1%[23456]}" = gui ] && { cp $W/*.raw /mnt/usb 2>/dev/null || { mkdir -p /mnt/usb; cp $W/*.raw /mnt/usb; }; }
vm 95 $L; R=$?
for s in $L; do dd if=$W/$s.raw of=$W/fs.img bs=1M skip=1 count=60 status=none; e2fsck -fn $W/fs.img >/dev/null 2>&1; echo "after $s: e2fsck $?, $(dumpe2fs -h $W/fs.img 2>/dev/null | grep '^Filesystem state' | tr -s ' ')"; done
[ "${1%[23456]}" = gui ] && for s in GUIBAD GUIBAD3 GUIPROP GUI2 GUILIVE GUIOK VF4 VF2 VFIX VFBOTH2 INO; do dd if=/mnt/usb/$s.raw of=$W/fs.img bs=1M skip=1 count=60 status=none; e2fsck -fn $W/fs.img >/dev/null 2>&1; echo "after $s: e2fsck $?, $(dumpe2fs -h $W/fs.img 2>/dev/null | grep '^Filesystem state' | tr -s ' ')"; done
rm -rf /mnt/usb; exit $R
