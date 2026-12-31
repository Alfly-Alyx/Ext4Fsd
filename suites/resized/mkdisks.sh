#!/bin/bash
# MB, ML : a second partition after some free space, primary and logical.  TS : partition smaller than its filesystem.  DM : damaged filesystem
W=${W:-/mnt/w}; m=$(mktemp -d)
fs() { truncate -s 0 $1; truncate -s $2M $1; mke2fs -q -F -t ${3:-ext4} -O ^metadata_csum_seed,^orphan_file $1; mount -o loop $1 $m; mkdir $m/d; for i in $(seq 60); do head -c $((i*700)) /dev/urandom >$m/d/f$i; done; for i in 1 2 3 4 5 6 7; do head -c 5M /dev/urandom >$m/b$i; done; (cd $m; find . -type f ! -name all.md5 | sort | xargs md5sum) >$W/list; cp $W/list $m/all.md5; sync; umount $m; }
put() { dd if=$1 of=$W/$2.raw bs=1M seek=$3 conv=notrunc,sparse status=none; }
fs $W/a.img 100; fs $W/b.img 50; fs $W/c.img 300; for s in MB ML TS DM; do truncate -s 0 $W/$s.raw; truncate -s 402M $W/$s.raw; done
printf '2048,100M,7\n%s,50M,7\n' $(((1+100+60)*2048)) | sfdisk -q $W/MB.raw; put $W/a.img MB 1; put $W/b.img MB 161
printf 'label: dos\n2048,399M,5\nstart=4096,size=100M,type=7\nstart=%s,size=50M,type=7\n' $((170*2048)) | sfdisk -q $W/ML.raw || sfdisk -d $W/ML.raw
put $W/a.img ML 2; put $W/b.img ML 170; sfdisk -d $W/ML.raw | grep start=
sgdisk -n1:2048:+200M -t1:0700 $W/TS.raw >/dev/null; put $W/c.img TS 1     # what follows the partition is still there
debugfs -w -R 'clri d' $W/a.img 2>/dev/null; sgdisk -n1:2048:+100M -t1:0700 $W/DM.raw >/dev/null; put $W/a.img DM 1
