#!/bin/bash
# suite.sh LABEL SUITE VERSION [ARG] : runs suites/SUITE with the files of pkg/VERSION on a fresh copy of /mnt/base.raw
export TOP=$(cd "$(dirname "$0")" && pwd); export PK=$TOP/pkg SYS=$TOP/pkg/$3; export DRV=$SYS
[ -f $SYS/uses ] && DRV=$PK/$(cat $SYS/uses)
for again in 1 2; do
S=$(mktemp -d); cp -r $TOP/suites/$2/. $S; cd $S; rm -rf /mnt/w sys pkg; mkdir -p sys pkg; cp $DRV/Ext2Fsd.sys $PK/test.cer sys; cp $SYS/* $PK/test.cer pkg
case $2 in trim|journal|churn|convert|rfull|rcrypt|rluks|resized|diskmgmt) LIMIT=${LIMIT:-130};; lukswrite) LIMIT=${LIMIT:-170};; bitlocker|bdegrow) LIMIT=${LIMIT:-130};; esac   # power cuts
rm -f /tmp/dump.log; echo "##### BEGIN $1 ($2, version $3)"; grep -m1 "model name" /proc/cpuinfo; T=$SECONDS; timeout -k 20 ${LIMIT:-100}m bash run.sh ${4:-fixed} 2>&1 | tee /tmp/suite.log; R=${PIPESTATUS[0]}
pkill -9 qemu-system; sleep 1; umount $S/m $S/x 2>/dev/null; losetup -D; cd /; [ $R = 0 ] || [ $2 = crashes ] || TOP=$TOP bash $TOP/dump.sh $1 $(basename $DRV) 2>&1 | tee /tmp/dump.log; rm -rf /mnt/w $S; echo "##### END $1 : exit $R, $((SECONDS-T)) s"
c() { grep -v "^IMG \|^+" /tmp/suite.log | grep -c "$1"; }; echo "$1 : exit $R, $((SECONDS-T)) s, FAIL $(c "\bFAIL ") TIMEOUT $(c "\bTIMEOUT ") ERROR $(c "\bERROR ")" >> /tmp/summary
  # not our driver: Windows itself read a performance counter that the machine does not have (rdpmc). Once more
  grep -q "stop code *0000003b, parameters *00000000c0000096 .*7f61 " /tmp/dump.log 2>/dev/null || break; echo "$1 : blue screen 0x3B of the machine, not of the driver" | tee -a /tmp/summary; done; exit 0
