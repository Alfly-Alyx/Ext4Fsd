#!/bin/bash
# disks.sh DIR : EA4 (ext4, checksums), EA3 (ext3, inodes of 128 bytes) with attributes written by Linux, NTF (NTFS)
W=$1; M=$(mktemp -d)
mk() { local n=$1; shift; truncate -s 65M $W/$n.raw; echo '2048,131072,7' | sfdisk -q $W/$n.raw; L=$(losetup -f --show -o 1048576 --sizelimit $((64<<20)) $W/$n.raw); }
for n in EA4 EA3; do mk $n; if [ $n = EA4 ]; then mkfs.ext4 -q -F -L $n -I 256 -O ^metadata_csum_seed,^orphan_file $L; else mkfs.ext3 -q -F -L $n -b 1024 -I 128 $L; fi
  mount -o acl,user_xattr $L $M; mkdir $M/linux; cd $M/linux; for f in plain long share1 share2 acl over; do echo $f > $f; setfattr -n trusted.t -v "t $f" $f; setfattr -n user.lin -v "l $f" $f; done
  setfattr -n user.long -v "$(printf 'L%.0s' $(seq 1 400))" long; setfacl -m u:1234:r acl over
  for f in share1 share2; do setfattr -n trusted.t -v same $f; setfattr -n user.lin -v same $f; setfattr -n user.long -v "$(printf 'S%.0s' $(seq 1 300))" $f; done
  cd /; umount $M; losetup -d $L; done
mk NTF; mkntfs -q -F -Q -s 512 -p 2048 -H 255 -S 63 $L; losetup -d $L
