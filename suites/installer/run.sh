#!/bin/bash
# run.sh volformat|foreign|upgrade (from the version of master)|plain|reinstall
. $TOP/suites/vm.sh; [ $1 = volformat ] && NET=1; touch $W/$1.txt; cp $PK/master/Ext2Fsd-setup.exe $W/old-setup.exe
FILES="$SYS/Ext2Fsd-setup.exe $PK/test.cer $TOP/suites/driver.ps1 $TOP/suites/dialogs.ps1 $W/$1.txt $W/old-setup.exe"; [ $1 = reinstall ] && T=35; vm ${T:-20}
