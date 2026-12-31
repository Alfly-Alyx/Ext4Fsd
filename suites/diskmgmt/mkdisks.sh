#!/bin/bash
# ext4 of 300 MB in a disk of 700 MB.  LX : partition of type Linux, that diskpart has no volume for.  MR : MBR.  The others : GPT
W=${W:-/mnt/w}; m=$(mktemp -d); i=$W/o.img; truncate -s 0 $i; truncate -s 300M $i; mke2fs -q -F -t ext4 -O ^metadata_csum_seed,^orphan_file $i; mount -o loop $i $m
mkdir $m/d; for n in $(seq 60); do head -c $((n*999)) /dev/urandom >$m/d/f$n; done; for n in 1 2 3 4 5; do head -c 9M /dev/urandom >$m/b$n; done
(cd $m; find . -type f ! -name all.md5 | sort | xargs md5sum) >$W/list; cp $W/list $m/all.md5; sync; umount $m; e2fsck -fn $i >/dev/null 2>&1 || echo "FAIL e2fsck of the start"
for s in GX SX OP OS NL LX MR; do truncate -s 0 $W/$s.raw; truncate -s 700M $W/$s.raw; t=0700; [ $s = LX ] && t=8300
  if [ $s = MR ]; then echo '2048,300M,7' | sfdisk -q $W/$s.raw; else sgdisk -n1:2048:+300M -t1:$t $W/$s.raw >/dev/null; fi; dd if=$i of=$W/$s.raw bs=1M seek=1 conv=notrunc,sparse status=none; done
