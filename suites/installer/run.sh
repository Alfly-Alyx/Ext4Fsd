#!/bin/bash
# run.sh volformat|foreign
. $TOP/suites/vm.sh; [ $1 = volformat ] && NET=1; touch $W/$1.txt
FILES="$SYS/Ext2Fsd-setup.exe $PK/test.cer $TOP/suites/driver.ps1 $W/$1.txt"; vm 20
