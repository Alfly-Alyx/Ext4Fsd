# mkdisk.sh DIR : disks with one LUKS partition, FILES.txt: sha256 of what is in the ext4 ones
D=$1; mkdir -p src/big m; for i in $(seq 0 60); do head -c $((i*i*997)) /dev/urandom > "src/file $i.bin"; done
mkdir -p 'src/été/deep/er'; head -c 90000001 /dev/urandom > src/big/big.bin; echo hello > 'src/été/deep/er/à lire.txt'; for i in $(seq 700); do echo $i > "src/été/n $i"; done
(cd src; find . -type f -printf '%P\0' | xargs -0 sha256sum) > FILES.txt
# name, partition type, mkfs, then options of luksFormat
mk() { local n=$1 t=$2 fs=$3 l p; shift 3; truncate -s 600M $D/$n.raw
  if [ $t = 7 ]; then echo '2048,,7' | sfdisk -q $D/$n.raw; else printf 'label: gpt\n2048,,CA7D7CCB-63ED-4C53-861C-1742536059CC\n' | sfdisk -q $D/$n.raw; fi
  l=$(losetup -fP --show $D/$n.raw); p=${l}p1; for i in 1 2 3 4 5; do [ -b $p ] && break; sleep 1; done
  printf premier-mot1 > k1; printf deux-mot2 > k2; cryptsetup luksFormat -q --key-file k1 "$@" $p || exit 1; cryptsetup luksAddKey -q --key-file k1 --iter-time 500 $p k2 || exit 1
  cryptsetup open --key-file k2 $p t || exit 1; mkfs.$fs /dev/mapper/t >/dev/null 2>&1; if [ $fs != xfs ]; then e2label /dev/mapper/t $n; mount /dev/mapper/t m; cp -r src/. m/; umount m; fi
  cryptsetup close t; cryptsetup luksDump $p | grep -iE 'version|cipher|sector|pbkdf|memory|hash|MK bits' | tr -s '\n\t ' ' '; echo " <- $n"; losetup -d $l; }
mk L1 7 ext4 --type luks1 --hash sha256
mk L2 gpt ext4 --type luks2 --label coffre --sector-size 4096
mk L3 gpt ext3 --type luks2 --sector-size 512 --pbkdf pbkdf2 --hash sha512 --key-size 256
mk LX gpt xfs --type luks2 --pbkdf pbkdf2
mk LC gpt ext4 --type luks2 --pbkdf pbkdf2 --cipher aes-cbc-essiv:sha256 --key-size 256
