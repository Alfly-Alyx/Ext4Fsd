#!/bin/bash
# G2 G3 G4 : 150 MB, nearly full, the partition grows to 300 MB.  S2 S3 S4 : 300 MB, the filesystem goes down to nearly what the files need
W=${W:-/mnt/w}; m=$(mktemp -d)
mk() { t=ext${1#?}; rm -f $W/fs.img; truncate -s $2M $W/fs.img; mke2fs -q -F -t $t -O ^metadata_csum_seed,^orphan_file $W/fs.img; mount -o loop $W/fs.img $m; }
fin() { (cd $m; find . -type f ! -name all.md5 | sort | xargs md5sum) >$W/list; cp $W/list $m/all.md5; sync; echo "$1: $(df -m $m | tail -1 | awk '{print $3" MB used, "$4" MB free"}'), $(find $m -type f | wc -l) files"; umount $m; e2fsck -fn $W/fs.img >/dev/null 2>&1 || echo "FAIL e2fsck $1"
  truncate -s 0 $W/$1.raw; truncate -s 402M $W/$1.raw; sgdisk -n1:2048:+$2M -t1:0700 $W/$1.raw >/dev/null; dd if=$W/fs.img of=$W/$1.raw bs=1M seek=1 conv=notrunc,sparse status=none; cp --sparse=always $W/$1.raw $W/$1.start; }
small() { for d in $(seq 40); do mkdir $m/D$d; for k in $(seq 10); do head -c $((RANDOM*2+100)) /dev/urandom >$m/D$d/f$k; done; done; }
for s in G2 G3 G4; do mk $s 150; small; i=0; while [ $(df -m --output=avail $m | tail -1) -gt 3 ]; do i=$((i+1)); head -c 2M /dev/urandom >$m/b$i; sync; done; fin $s 150; done
for s in S2 S3 S4; do mk $s 300; for i in $(seq 44); do head -c 4M /dev/urandom >$m/x$i; done; sync; small; for i in $(seq 27); do head -c 2M /dev/urandom >$m/b$i; done; sync; rm $m/x*; sync; for i in 28 29 30 31 32; do head -c 4M /dev/urandom >$m/b$i; done; fin $s 300; done
