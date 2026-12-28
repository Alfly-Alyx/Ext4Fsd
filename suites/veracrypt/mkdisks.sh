# mkdisks.sh DIR : encrypted partitions and container files with ext2, ext3 and ext4. Runs in a new, empty copy of this folder
set -e; . ./vol.sh; D=$1; mkdir -p $D plain/m src; cd plain
for i in $(seq 40); do head -c $((i*2900)) /dev/urandom > ../src/f$i; done; mkdir -p "../src/été 😀/sous"; head -c 3000000 /dev/urandom > "../src/été 😀/sous/grand.bin"; (cd ../src; find . -type f | sort | xargs -d '\n' sha256sum > ../sums.txt; mv ../sums.txt .)
X="-O ^metadata_csum_seed,^orphan_file"
# fs NAME TYPE SIZE_MB : 256 KB less than the encrypted volume. big.bin is in many pieces
fs() { n=$1; t=$2; s=$3; shift 3; truncate -s $((s*1024-256))K $n.img; mke2fs -q -F -t $t -L $n -d ../src "$@" $n.img; }
frag() { mount -o loop $1.img m; mkdir m/tmp; for i in $(seq 3000); do head -c 16384 /dev/zero > m/tmp/$i; done; sync; dd if=/dev/zero of=m/fill bs=1M status=none 2>/dev/null || true; sync; find m/tmp -type f -name '*[02468]' -delete; sync; head -c 20000000 /dev/urandom > m/big.bin; sync; find m/tmp m/fill -delete; (cd m; sha256sum ./big.bin >> sums.txt); sync; filefrag m/big.bin; umount m; }
for n in HDD SSD SSD0; do fs $n ext4 300 -b 4096 $X; frag $n; done
fs P2 ext2 100; fs P3 ext3 100; fs C2 ext2 100; fs C3 ext3 100; fs C4 ext4 100 $X; fs LOCK ext4 100 $X; fs PBAD ext4 200 -b 4096 $X; fs CBAD ext4 200 -b 4096 $X
for n in PBAD CBAD; do debugfs -w -R 'ssv free_blocks_count 7' $n.img 2>/dev/null; debugfs -w -R 'sif /f7 links_count 9' $n.img 2>/dev/null; e2fsck -fn $n.img >/dev/null 2>&1 && exit 9; done
# used by Linux when it was copied: the journal has to be recovered
fs RO ext4 100 $X; mount -o loop RO.img m; echo bonjour > m/hello.txt; sync; cp RO.img RO.live; umount m; mv RO.live RO.img; dumpe2fs -h RO.img 2>/dev/null | grep -o needs_recovery
part() { s=$(($(stat -c %s $2)/1048576)); truncate -s $((s+2))M $D/$1.raw; echo "2048,$((s*2048)),7" | sfdisk -q $D/$1.raw; dd if=$2 of=$D/$1.raw bs=1M seek=1 conv=notrunc status=none; }
for n in HDD SSD SSD0 P2 P3 LOCK PBAD; do s=$(($(stat -c %s $n.img)/1048576+1)); enc $n.img $n.hc $s; part $n $n.hc; done
truncate -s 60M LUKS.hc; echo -n $PW | cryptsetup luksFormat -q --type luks2 --pbkdf pbkdf2 --pbkdf-force-iterations 1000 LUKS.hc -; part LUKS LUKS.hc
truncate -s 1000M HOST.ntfs; mkfs.ntfs -q -F -L HOST HOST.ntfs; mkdir -p h; ntfs-3g HOST.ntfs h
for n in C2 C3 C4 RO CBAD; do enc $n.img $n.hc $(($(stat -c %s $n.img)/1048576+1)); cp $n.hc h/; [ $n != RO ] || sha256sum < RO.hc > ../ro.sum; done; enc - NEW.hc 100; cp NEW.hc h/; umount h; part HOST HOST.ntfs
# pulled out while files are written: ext4 and NTFS in the same kind of volume
for n in E N; do if [ $n = E ]; then fs V$n ext4 200 $X; else truncate -s $((200*1024-256))K V$n.img; mkfs.ntfs -q -F -L V$n V$n.img; fi; enc V$n.img V$n.hc 201; done; part UEXT VE.hc; part UNTFS VN.hc
truncate -s 450M UHOST.ntfs; mkfs.ntfs -q -F -L UHOST UHOST.ntfs; ntfs-3g UHOST.ntfs h; cp VE.hc VN.hc h/; umount h; part UHOST UHOST.ntfs
cd ..; for n in LOCK LUKS; do dd if=$D/$n.raw bs=1M skip=1 status=none | sha256sum > $n.sum; done; du -m $D/*.raw
