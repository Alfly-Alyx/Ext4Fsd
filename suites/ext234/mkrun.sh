#!/bin/bash
# mkrun.sh out.raw : 8 GiB ext4 volume with a file of more than 4 GiB in one contiguous run
truncate -s 8194M $1; echo '2048,16777216,7' | sfdisk -q $1
L=$(losetup -f --show -o 1048576 --sizelimit $((8<<30)) $1)
mkfs.ext4 -q -F -L E4RUN -O ^has_journal,^resize_inode,sparse_super2,^metadata_csum_seed,^orphan_file -E num_backup_sb=0 -G 64 $L
S=$(mktemp); python3 run.py sparse $S; debugfs -w -R "write $S sparse.bin" $L; rm $S
M=$(mktemp -d); mount $L $M; python3 run.py write $M/run.bin $((4<<30)) 65536; python3 run.py write $M/small.bin 0 65536; sync; filefrag -v $M/sparse.bin | sed -n 1,6p; filefrag -v $M/run.bin | tail -3; filefrag $M/run.bin; umount $M; e2fsck -fn $L | tail -1; losetup -d $L
