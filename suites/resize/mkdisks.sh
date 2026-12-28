#!/bin/bash
# mkdisks.sh : 700 MB disks with one 300 MB partition holding ext2, ext3 or ext4; files at the beginning and at the end of it
W=${W:-/mnt/w}; BASIC=0700; LINUX=8300
last() { filefrag -v $1 | awk -F'[.: ]+' '/^ *[0-9]+:/{print $6}' | sort -n | tail -1; }
part() { rm -f $W/$1.raw; truncate -s 700M $W/$1.raw; case $2 in mbr7) echo '2048,614400,7' | sfdisk -q $W/$1.raw;; mbr83) echo '2048,614400,83' | sfdisk -q $W/$1.raw;; *) sgdisk -n1:2048:+300M -t1:$2 $W/$1.raw >/dev/null;; esac; }
for t in ext2 ext3 ext4; do i=$W/$t.img; rm -f $i; truncate -s 300M $i; mke2fs -q -F -t $t -L VOL$t -O ^metadata_csum_seed,^orphan_file $i; m=$(mktemp -d); mount -o loop $i $m; mkdir $m/d; for n in $(seq 50); do echo "file $n" >$m/d/f$n; done
  # end.bin : of 6 files of 40 MB, the one that is nearest to the end of the volume
  for n in 1 2 3 4 5 6; do head -c 40M /dev/urandom >$m/p$n; sync; done; e=$(for n in 1 2 3 4 5 6; do echo "$(last $m/p$n) $m/p$n"; done | sort -n | tail -1 | cut -d' ' -f2); mv $e $m/end.bin; rm $m/p?
  head -c 20M /dev/urandom >$m/begin.bin; (cd $m; find . -type f ! -name '*.md5' | sort | xargs md5sum) >$W/$t.md5; cp $W/$t.md5 $m/all.md5; sync
  echo "$t: end.bin last block $(last $m/end.bin) of 76800"; umount $m; e2fsck -fn $i >/dev/null 2>&1 || echo "e2fsck $t"; done
#     serial  partition type  filesystem
while read -r s p t; do part $s $p; dd if=$W/$t.img of=$W/$s.raw bs=1M seek=1 conv=notrunc,sparse status=none; done <<L
RAWGROW $BASIC ext4
RAWSHRK $BASIC ext4
RAWPS mbr7 ext2
RAWLNX $LINUX ext4
D4 $BASIC ext4
D4L $LINUX ext4
D3 mbr83 ext3
D2 mbr7 ext2
S1 $BASIC ext4
S3 $BASIC ext4
S7 $BASIC ext4
OWN4 $BASIC ext4
OWN2 mbr7 ext2
OWNL $LINUX ext4
GUI $BASIC ext4
L
