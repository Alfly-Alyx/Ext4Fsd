#!/bin/bash
# mkdisks.sh : a filesystem of 300 MB in a partition of 200 MB (S..) or 400 MB (B..). J: the journal is not replayed yet
W=${W:-/mnt/w}
for t in ext2 ext3 ext4; do i=$W/$t.img; rm -f $i $W/$t-j.img; truncate -s 300M $i; mke2fs -q -F -t $t -b 1024 -L VOL$t -O ^metadata_csum_seed,^orphan_file $i; m=$(mktemp -d); mount -o loop $i $m
  for n in $(seq 60); do mkdir $m/D$n; for k in 1 2 3 4; do head -c 500000 /dev/urandom >$m/D$n/f$k; done; done; (cd $m; find . -type f | sort | xargs md5sum) >$W/list; cp $W/list $m/all.md5; sync
  [ $t = ext4 ] && { for n in $(seq 100); do echo $n >$m/j$n; done; sync; cp $i $W/$t-j.img; }; umount $m; e2fsck -fn $i >/dev/null 2>&1 || echo "e2fsck $t"; done
dumpe2fs -h $W/ext4-j.img 2>/dev/null | grep -q needs_recovery || echo 'NO PENDING JOURNAL'
#      serial MB kind image
while read -r s z p i; do r=$W/$s.raw; rm -f $r; truncate -s 500M $r; [ $p = gpt ] && sgdisk -n1:2048:+${z}M -t1:0700 $r >/dev/null || echo "2048,$((z*2048)),7" | sfdisk -q $r
  dd if=$W/$i.img of=$r bs=1M seek=1 count=$z conv=notrunc,sparse status=none; md5sum <$r >$W/$s.md5; cp --sparse=always $r $W/$s.start; done <<L
S2 200 mbr ext2
S3 200 mbr ext3
S4 200 gpt ext4
S4J 200 gpt ext4-j
SC 200 gpt ext4-j
B4 400 gpt ext4
B2 400 mbr ext2
L
