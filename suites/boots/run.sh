#!/bin/bash
# run.sh none|driver : restarts Windows 20 times, without any driver of ours on the disk or with it started at boot
. $TOP/suites/vm.sh; [ "$1" = none ] || FILES="$SYS/Ext2Fsd.sys $PK/test.cer"
vm 55
