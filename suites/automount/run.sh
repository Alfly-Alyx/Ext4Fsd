#!/bin/bash
. $TOP/suites/vm.sh; O=$W/vhd; rm -rf $O src; mkdir -p $O src; (cd $O; mkdir src; echo "bonjour ext" > src/hello.txt
fs() { truncate -s 32M $1; mke2fs -q -O ^metadata_csum_seed,^orphan_file -t $2 -L $3 -d src -F $1; }
fs a.img ext4 AMBR; fs b1.img ext2 BGPT2; fs b2.img ext3 BGPT3; fs c.img ext4 CBASIC; fs d.img ext4 DBOOT; fs e.img ext4 EOPTOUT; fs f.img ext4 FLETTER
for x in a d e f; do truncate -s 40M $x.raw; echo '2048,65536,83' | sfdisk -q $x.raw; dd if=$x.img of=$x.raw bs=1M seek=1 conv=notrunc status=none; done
truncate -s 72M b.raw; sgdisk -n1:2048:+32M -t1:8300 -n2:0:+32M -t2:8300 b.raw >/dev/null
dd if=b1.img of=b.raw bs=1M seek=1 conv=notrunc status=none; dd if=b2.img of=b.raw bs=1M seek=33 conv=notrunc status=none
truncate -s 40M c.raw; sgdisk -n1:2048:+32M -t1:0700 c.raw >/dev/null; dd if=c.img of=c.raw bs=1M seek=1 conv=notrunc status=none
for x in a b c d e f; do qemu-img convert -O vpc -o subformat=fixed,force_size=on $x.raw $x.vhd; done
for x in e f; do dumpe2fs -h $x.img 2>/dev/null | sed -n 's/^Filesystem UUID: *//p' > $x.uuid; done)
cp $PK/master/Ext2Srv.exe $W/Ext2Srv-old.exe; cp $SYS/Ext2Srv.exe $W/Ext2Srv-new.exe; R=0
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $W/Ext2Srv-old.exe $W/Ext2Srv-new.exe $PK/redist/vcruntime140.dll $PK/redist/vcruntime140_1.dll $PK/redist/msvcp140.dll $O/*.vhd $O/*.uuid"
for w in 'ci-test 1' 'cmp 1' 'ci-test 0'; do echo "$w" > guest/which.txt; vm 14 || R=1; done; exit $R
