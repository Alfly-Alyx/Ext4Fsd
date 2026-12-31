#!/bin/bash
# what Windows does when an ext volume is resized, without and with the driver. The driver of this suite is a study
# (test/resize-study): it writes the requests it gets to the debug port, which QEMU puts in $W/dbg.log
. $TOP/suites/vm.sh; FILES="$SYS/Ext2Fsd.sys $PK/test.cer $PK/resize2fs.exe $PK/e2fsck.exe $TOP/suites/driver.ps1"; bash mkdisks.sh
D="RAWGROW RAWSHRK RAWPS RAWLNX D4 D4L D3 D2 S1 S3 S7 OWN4 OWN2 OWNL GUI"
eval "$(declare -f vm | sed 's#-vga std#-debugcon file:$W/dbg.log -global isa-debugcon.iobase=0xe9 -vga std#')"; vm 50 $D; R=$?
echo "===== REQUESTS"; tr -d '\r' <$W/dbg.log | grep -a -v ' System ' | grep -a -vE ' IOCTL (70000|2d1400|70048|70024|4d0008|2d0c14|560048|700f0|560000|2d1c00|2d1480|2d1084|70214|70050|700010|700140|70016) ' | cut -d' ' -f2- | uniq -c | cut -c1-150 | head -1500
echo "===== LINUX, after"
for s in $D; do o=$(sfdisk -d $W/$s.raw 2>/dev/null | sed -n 's/.*start= *\([0-9]*\), size= *\([0-9]*\).*/\1 \2/p' | head -1); set -- $o; [ "$2" ] || { echo "LINUX $s NO PARTITION: $(sfdisk -d $W/$s.raw 2>&1 | tail -2 | tr '\n' ' ')"; continue; }
  dd if=$W/$s.raw of=$W/fs.img bs=1M iflag=skip_bytes,count_bytes skip=$(($1*512)) count=$(($2*512)) conv=sparse status=none; truncate -s $(($2*512)) $W/fs.img; b=$(dumpe2fs -h $W/fs.img 2>/dev/null | awk '/^Block count/{c=$3}/^Block size/{print c*$3/1048576}'); m=$(mktemp -d)
  e2fsck -fn $W/fs.img >$W/f 2>&1; f=$?; if mount -o loop,ro $W/fs.img $m 2>$W/err; then n="bad files $(cd $m; md5sum -c --quiet all.md5 2>/dev/null | wc -l)"; umount $m; else n="NOT MOUNTED ($(tail -1 $W/err | cut -c1-90))"; fi
  echo "LINUX $s partition $(($2/2048)) MB, filesystem ${b:-none} MB, e2fsck $f, $n"; done
exit $R
