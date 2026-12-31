#!/bin/bash
# look.sh DISK... : every partition of the disks at the end, read by Linux
W=${W:-/mnt/w}; bad=0; m=$(mktemp -d)
for s in "$@"; do o=0; while read -r st sz ty; do [ "$ty" = 5 ] || [ "$ty" = f ] && continue; [ $st -ge $o ] || { echo "FAIL LINUX $s partitions overlap"; bad=1; }; o=$((st+sz)); [ $o -le $(($(stat -c %s $W/$s.raw)/512)) ] || { echo "FAIL LINUX $s after the end of the disk"; bad=1; }
    dd if=$W/$s.raw of=$W/p.img bs=1M iflag=skip_bytes,count_bytes skip=$((st*512)) count=$((sz*512)) conv=sparse status=none; truncate -s $((sz*512)) $W/p.img; b=$(dumpe2fs -h $W/p.img 2>/dev/null | awk '/^Block count/{c=$3}/^Block size/{print c*$3/1048576}'); e2fsck -fn $W/p.img >$W/f 2>&1; f=$?; n=-1
    mount -o loop,ro $W/p.img $m 2>/dev/null && { n=$(cd $m; md5sum -c --quiet all.md5 2>/dev/null | wc -l); umount $m; }
    r="LINUX $s partition at $((st/2048)), $((sz/2048)) MB, filesystem $b MB, e2fsck $f, bad files $n"; if [ $s != DM ] && { [ $f != 0 ] || [ $n != 0 ]; }; then echo "FAIL $r"; bad=1; else echo "OK   $r"; fi
  done < <(sfdisk -d $W/$s.raw | sed -n 's/.*start= *\([0-9]*\), size= *\([0-9]*\), type=\([^,]*\).*/\1 \2 \3/p'); done; exit $bad
