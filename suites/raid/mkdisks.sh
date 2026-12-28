# mkdisks.sh DIR : members of a RAID, LVM and LUKS that have an ext superblock, made by mdadm, lvm2 and cryptsetup
set -e; D=$1; mkdir -p $D s; cd s; mkdir -p src m; for i in $(seq 40); do head -c $((i*900)) /dev/urandom > src/f$i; done
fs() { n=$1; t=$2; shift 2; truncate -s 60M $n.img; mke2fs -q -F -t $t -L $n -d src "$@" $n.img; }
X="-O ^metadata_csum_seed,^orphan_file"; md=/dev/md70
# raid NAME LEVEL METADATA COUNT INSIDE : the first member is NAME.img. INSIDE is the file system in the RAID, or none
raid() { n=$1; l=(); for i in $(seq $4); do f=$n.img; [ $i = 1 ] || { f=$n-$i.x; cp $n.img $f; }; l+=($(losetup -f --show $f)); done
  mdadm --create $md --run --assume-clean --level=$2 --metadata=$3 --raid-devices=$4 "${l[@]}" </dev/null 2>&1 | tail -1
  if [ $5 != none ]; then mke2fs -q -F -t $5 $([ $5 = ext4 ] && echo $X) -L $n -d src $md
    if [ $5 = ext2 ]; then mount $md m; echo x > m/x; sync; cp $n.img $n.live; umount m; fi; fi
  udevadm settle; mdadm --stop $md 2>/dev/null; losetup -d "${l[@]}"; [ ! -f $n.live ] || mv $n.live $n.img; }
# an old ext4, the RAID contains something else
for n in OLD12 OLD10 OLD90 OLDLVM OLDLUKS1 OLDLUKS2; do fs $n ext4 $X; done; fs OLD11 ext4 $X
raid OLD12 1 1.2 2 none; raid OLD11 1 1.1 2 none; raid OLD10 5 1.0 3 none; raid OLD90 5 0.90 3 none
# a mirror with ext4, and one with ext2 that was copied while it was in use; a striped set
for n in MIR10 MIR90 MIRLIVE STR10; do truncate -s 60M $n.img; done
raid MIR10 1 1.0 2 ext4; raid MIR90 1 0.90 2 ext4; raid MIRLIVE 1 1.0 2 ext2; raid STR10 0 1.0 2 ext4
dd if=OLDLVM.img of=sb bs=1024 skip=1 count=1 status=none; L=$(losetup -f --show OLDLVM.img); pvcreate -ff -y $L 2>&1 | tail -1; losetup -d $L; dd if=sb of=OLDLVM.img bs=1024 seek=1 conv=notrunc status=none
for v in 1 2; do echo secret12345 | cryptsetup luksFormat -q --type luks$v --pbkdf pbkdf2 --pbkdf-force-iterations 1000 OLDLUKS$v.img -; dd if=sb of=OLDLUKS$v.img bs=1024 seek=1 conv=notrunc status=none; done
# the RAID was removed, then the partition was formatted: these must still be written to
for n in NEW12 NEW10 NEW90; do truncate -s 60M $n.img; done
raid NEW12 1 1.2 2 none; raid NEW10 1 1.0 2 none; raid NEW90 1 0.90 2 none; for n in NEW12 NEW10 NEW90; do fs $n ext4 $X; done
# damaged group descriptors, the volume has only one group
fs ONEGRP ext4 $X; head -c 4096 /dev/zero | tr '\0' '\377' | dd of=ONEGRP.img bs=4096 seek=1 conv=notrunc status=none
for n in *.img; do n=${n%.img}; echo "$n: $(stat -c %s $n.img) bytes, ext magic $(od -An -tx2 -j1080 -N2 $n.img), $(blkid -p -o value -s TYPE $n.img || echo 'blkid finds nothing')"; truncate -s 62M $D/$n.raw; echo '2048,122880,7' | sfdisk -q $D/$n.raw; dd if=$n.img of=$D/$n.raw bs=1M seek=1 conv=notrunc status=none; done
