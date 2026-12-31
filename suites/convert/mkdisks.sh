# mkdisks.sh DIR : disks with one ext4 partition, made smaller by 32 MB before the conversion (not CB, CM). FILES.txt: sha256 of the files
D=$1; mkdir -p src/big m; for i in $(seq 0 60); do head -c $((i*i*997)) /dev/urandom > "src/file $i.bin"; done
mkdir -p 'src/été/deep/er'; head -c 60000001 /dev/urandom > src/big/big.bin; echo hello > 'src/été/deep/er/à lire.txt'; for i in $(seq 700); do echo $i > "src/été/n $i"; done
(cd src; find . -type f -printf '%P\0' | xargs -0 sha256sum) > FILES.txt
mk() { local n=$1 mb=$2 less=$3 fill=$4 l; truncate -s $((mb+2))M $D/$n.raw; echo "2048,$((mb*2048)),7" | sfdisk -q $D/$n.raw; l=$(losetup -f --show -o 1048576 --sizelimit $((mb*1048576)) $D/$n.raw)
  mkfs.ext4 -q -F -L $n $l || exit 1; mount $l m; cp -r src/. m/; [ $fill = 0 ] || head -c ${fill}M /dev/urandom > m/big/fill.bin; umount m; e2fsck -fy $l >/dev/null 2>&1; [ $less = 0 ] || resize2fs -f $l $((mb-less))M 2>&1 | tail -2; e2fsck -fn $l | tail -1; losetup -d $l; }
mk C1 300 32 0; mk C2 1500 32 1100; mk CB 300 0 0; mk CO 300 32 0; mk CM 400 0 0; mk CN 300 32 0
