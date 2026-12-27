# mkdisks.sh dir : ext4 / ntfs / fat32 disks with the same layout, the name is the serial and the label
set -e; cd $1; M=1048576
one() { n=$1 fs=$2 attr=$3 tbl=$4; rm -f fs.img; truncate -s 64M fs.img
 case $fs in ext4) mke2fs -q -F -t ext4 -O ^metadata_csum_seed,^orphan_file -L $n ${5:+-U $5} fs.img; t=8300; m=83;; ntfs) mkfs.ntfs -q -F -Q -s 512 -p 2048 -H 255 -S 63 -L $n fs.img >/dev/null; t=0700; m=7;; fat) mkfs.vfat -F 32 -s 1 -h 2048 -n $n fs.img >/dev/null; t=0700; m=c;; esac
 truncate -s 80M $n.raw; if [ "$tbl" = mbr ]; then echo "2048,131072,$m" | sfdisk -q $n.raw; else sgdisk -n1:2048:+64M -t1:$t ${attr:+-A 1:set:$attr} $n.raw >/dev/null; fi
 dd if=fs.img of=$n.raw bs=1M seek=1 conv=notrunc status=none; echo $n >> list; }
rm -f list
for f in ext4:E ntfs:N fat:F; do k=${f%:*} p=${f#*:}; one ${p}BASE $k; one ${p}NOLET $k 63; one ${p}HIDE $k 62; one ${p}RO $k 60; one ${p}MBR $k "" mbr; done
i=1; for n in ETMP ESAV EOPT; do one $n ext4 "" "" 0000000$i-0000-0000-0000-000000000000; i=$((i+1)); done
rm fs.img; cat list | tr '\n' ' '
