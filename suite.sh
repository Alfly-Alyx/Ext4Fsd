#!/bin/bash
# suite.sh LABEL VERSION SUITE : tests pkg/VERSION on a fresh copy of /mnt/base.raw
[ $3 = pull ] && { export MODE=pull; set -- $1 $2 dataloss; }
[ $3 = profile ] && { export MODE=profile; set -- $1 $2 speed; }
export TOP=$(cd "$(dirname "$0")" && pwd); S=$(mktemp -d); cp -r $TOP/suites/$3/. $S; cd $S; mkdir -p sys out
cp $TOP/pkg/$2/Ext2Fsd.sys $TOP/pkg/test.cer sys; cp $TOP/pkg/$2/*.map $TOP/pkg/$2/*.pdb sys 2>/dev/null; echo "##### BEGIN $1"; cat $TOP/pkg/$2/commit.txt; grep -m1 'model name' /proc/cpuinfo; T=$SECONDS
timeout -k 20 150m bash run.sh $1 2>&1 | tee /tmp/suite.log; R=${PIPESTATUS[0]}
pkill -9 qemu-system; sleep 1; losetup -D; cp out/results.json /tmp/results-$1.json 2>/dev/null; cd /; rm -rf /mnt/w $S; echo "##### END $1 : exit $R, $((SECONDS-T)) s"
