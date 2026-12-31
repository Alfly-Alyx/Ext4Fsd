#!/bin/bash
# run.sh volformat|foreign|upgrade (from the version of master)|plain|reinstall|update (over the version of master)|update071 (over the published 0.71)|page
. $TOP/suites/vm.sh; [ $1 = volformat -o $1 = page ] && NET=1; A=$1; O=master; [ $A = update071 ] && { A=update; O=v071; }; set -- $A; touch $W/$1.txt; cp $PK/$O/Ext2Fsd-setup.exe $W/old-setup.exe
FILES="$SYS/Ext2Fsd-setup.exe $PK/test.cer $TOP/suites/driver.ps1 $TOP/suites/dialogs.ps1 $W/$1.txt $W/old-setup.exe $SYS/Ext2Srv.exe $SYS/Ext2Fsd.sys"; [ $1 = reinstall -o $1 = update ] && T=35; vm ${T:-20}
