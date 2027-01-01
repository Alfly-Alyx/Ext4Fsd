#!/bin/bash
# run.sh [pull] : pull = only the disks that are pulled out while files are written, 10 minutes
MODE=${1:-all}; echo $MODE > guest/mode.txt
. $TOP/suites/vm.sh; DEBIAN_FRONTEND=noninteractive apt-get install -y cryptsetup-bin lvm2 >/dev/null || exit 1; bash mkdisk.sh $W 2>&1 | sed 's/^/linux: /'; [ -f made ] || exit 1
used() { du -m $W/$1.raw | cut -f1; }; for s in SSDT SSDN; do echo "linux: $s uses $(used $s) MB"; done
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 $TOP/suites/menu.ps1 $TOP/suites/luks/lib.ps1 $PWD/k.ps1 FILES.txt $TOP/suites/dialogs.ps1 $TOP/suites/place.ps1 $SYS/extkey.dll $SYS/uext.dll $SYS/e2fsck.exe $SYS/Ext2Fsd.inf $SYS/Ext2Srv.exe $SYS/Ext2Mgr.exe $SYS/vcruntime140.dll $SYS/vcruntime140_1.dll $SYS/mfc140.dll"; [ $MODE = pull ] && { vm 40 UW UP; r=$?; for s in UW UP; do python3 check.py $W $s final || r=1; done; exit $r; }
vm 140 W1 W2 W3 WF WD WL WH PL SSDT SSDN UW UP; r=$?
for s in SSDT SSDN; do echo "linux: $s uses $(used $s) MB at the end"; done; t=$(used SSDT); [ $t -lt 400 ] && echo "OK   linux: TRIM reached the disk ($t MB used)" || { echo "FAIL linux: TRIM didn't reach the disk ($t MB used)"; r=1; }
t=$(used SSDN); [ $t -ge 400 ] && echo "OK   linux: no TRIM without the flag ($t MB used)" || { echo "FAIL linux: TRIM although the volume doesn't allow it ($t MB used)"; r=1; }
[ "$(sha256sum < $W/WH.raw)" = "$(cat WH.sum)" ] && echo "OK   linux: WH, hibernated, not modified" || { echo "FAIL linux: WH was modified"; r=1; }
for f in $W/*.cut.raw; do [ -f $f ] || { echo "FAIL linux: no cut"; r=1; break; }; n=$(basename $f .cut.raw); mv $f $W/$n.raw; python3 check.py $W $n || r=1; rm $W/$n.raw; done
for s in W1 W2 W3 WF WD WL PL SSDT SSDN UW UP; do python3 check.py $W $s final || r=1; done; exit $r
