#!/bin/bash
# E*, GE, GA : ext4 as big as its partition of 300 MB.  R*, GR : ext4 of 150 MB in a partition of 300 MB.  F* : files in many pieces
W=${W:-/mnt/w}; m=$(mktemp -d); O="-O ^metadata_csum_seed,^orphan_file"
fin() { (cd $m; find . -type f ! -name all.md5 | sort | xargs md5sum) >$W/list; cp $W/list $m/all.md5; sync; umount $m; e2fsck -fn $1 >/dev/null 2>&1 || echo "FAIL e2fsck $1"; }
for t in 300 150; do i=$W/fs$t.img; truncate -s 0 $i; truncate -s ${t}M $i; mke2fs -q -F -t ext4 $O $i; mount -o loop $i $m; for n in $(seq 50); do head -c $((n*999)) /dev/urandom >$m/f$n; done; for n in 1 2 3 4; do head -c 8M /dev/urandom >$m/b$n; done; fin $i; done
i=$W/frag.img; truncate -s 0 $i; truncate -s 300M $i; mke2fs -q -F -t ext4 $O $i; mount -o loop $i $m; mkdir $m/h; for n in $(seq 3000); do head -c 64K /dev/urandom >$m/h/$n; done; sync; for n in $(seq 1 2 3000); do rm $m/h/$n; done; sync; for n in 1 2 3; do head -c 20M /dev/urandom >$m/piece$n; sync; done; filefrag $m/piece* | sed 's/^/before: /'; fin $i
for d in E1:300 E2:300 GE:300 GA:300 R1:150 R2:150 R3:150 GR:150 F0:rag F1:rag F2:rag; do s=${d%:*}; f=$W/fs${d#*:}.img; [ ${d#*:} = rag ] && f=$W/frag.img; truncate -s 0 $W/$s.raw; truncate -s 700M $W/$s.raw; sgdisk -n1:2048:+300M -t1:0700 $W/$s.raw >/dev/null; dd if=$f of=$W/$s.raw bs=1M seek=1 conv=notrunc,sparse status=none; done
