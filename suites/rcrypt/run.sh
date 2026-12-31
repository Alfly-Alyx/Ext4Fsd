#!/bin/bash
# resizing ext in BitLocker, VeraCrypt and LUKS volumes
. $TOP/suites/vm.sh; . ./vol.sh; export DEBIAN_FRONTEND=noninteractive; U=https://github.com/veracrypt/VeraCrypt/releases/download/VeraCrypt_1.26.24
curl -sSfL --retry 4 -o vc.deb $U/veracrypt-console-1.26.24-Ubuntu-24.04-amd64.deb && curl -sSfL --retry 4 -o VeraCrypt.msi $U/VeraCrypt_Setup_x64_1.26.24.msi && apt-get install -y ./vc.deb cryptsetup-bin >/dev/null || exit 1
P=Test-1234-abcd; mkdir -p m h; X="-O ^metadata_csum_seed,^orphan_file"
fill() { mount -o loop $1 m && { mkdir m/d; for i in $(seq 60); do head -c $((i*3000)) /dev/urandom >m/d/f$i; done; head -c 60M /dev/urandom >m/fill; sync; head -c 50M /dev/urandom >m/big; sync; rm m/fill; (cd m; find . -type f ! -name all.md5 | sort | xargs md5sum) >list; cp list m/all.md5; umount m; }; }
disk() { truncate -s 0 $W/$1.raw; truncate -s 702M $W/$1.raw; sgdisk -n1:2048:+$2M -t1:0700 $W/$1.raw >/dev/null; [ -z "$3" ] || dd if=$3 of=$W/$1.raw bs=1M seek=1 conv=notrunc status=none; }
# BE: ext4 in BitLocker, BN: NTFS in BitLocker for comparison, both are made in Windows
disk BE 300; disk BN 300
# VP: partition of VeraCrypt, HOST: container file on NTFS
truncate -s $((300*1024-256))K v.img; mke2fs -q -F -t ext4 $X v.img; fill v.img; enc v.img v.hc 300; disk VP 300 v.hc
truncate -s $((200*1024-256))K c.img; mke2fs -q -F -t ext4 $X c.img; fill c.img; enc c.img c.hc 200
truncate -s 600M host.img; mkfs.ntfs -q -F host.img; ntfs-3g host.img h; cp c.hc h/C.hc; umount h; disk HOST 600 host.img
# LUKS: only the partition can be changed in Windows, the driver of ExtFS doesn't write in LUKS volumes
luks() { truncate -s 0 l.img; truncate -s 300M l.img; echo -n $P | cryptsetup luksFormat -q --type $2 --pbkdf-force-iterations ${3:-4} $([ $2 = luks2 ] && echo --pbkdf pbkdf2) l.img - ; echo -n $P | cryptsetup open --key-file - l.img lk; mke2fs -q -F -t ext4 $X /dev/mapper/lk
  mount /dev/mapper/lk m; head -c 60M /dev/urandom >m/a; head -c 150M /dev/urandom >m/fill; sync; head -c 40M /dev/urandom >m/big; sync; rm m/fill; (cd m; md5sum a big) >list; cp list m/all.md5; umount m; cryptsetup close lk; disk $1 300 l.img; }
luks L1 luks1 1000; luks L2 luks2 1000; luks LW luks2 1000
FILES="$SYS/Ext2Fsd.sys $SYS/uext.dll $PK/test.cer $PK/resize2fs.exe $PK/e2fsck.exe $SYS/Ext2Mgr.exe $SYS/mfc140.dll $SYS/vcruntime140.dll $SYS/vcruntime140_1.dll $TOP/suites/driver.ps1 $TOP/suites/vol.ps1 VeraCrypt.msi"; vm 60 BE BN VP HOST L1 L2 LW; R=$?
bad=0; ck() { [ "$2" = "$3" ] && echo "OK   LINUX $1 = $2" || { echo "FAIL LINUX $1 = $2, expected $3"; bad=1; }; }
look() { e2fsck -fn $2 >f 2>&1; ck "$1 e2fsck" $? 0; mount -o ro $4 $2 m && { ck "$1 wrong files" "$(cd m; md5sum -c --quiet all.md5 2>/dev/null | wc -l)" 0; echo "LINUX $1 size $(df -m --output=size m | tail -1) MB, expected about $3"; umount m; } || ck "$1 mount" no yes; }
L=$(losetup -fP --show $W/BE.raw); udevadm settle; sleep 1; printf $P | cryptsetup open --type bitlk --key-file - ${L}p1 bl && { look BE /dev/mapper/bl 300; cryptsetup close bl; } || ck 'BE opened' no yes; losetup -d $L
sfdisk -d $W/VP.raw | tail -1; dd if=$W/VP.raw of=v2.hc bs=1M skip=1 count=300 status=none; dec v2.hc && { look VP $V 300 -oloop,noload; undec v2.hc; } || ck 'VP opened' no yes
L=$(losetup -rf --show -o 1048576 $W/HOST.raw); ntfs-3g -o ro $L h && { ls -l h/*.hc; cp h/C.hc c2.hc; umount h; dec c2.hc && { look C $V 'see the log' -oloop,noload; undec c2.hc; } || ck 'C opened' no yes; }; losetup -d $L
# LUKS: the partition was changed by Windows, the rest is done here with the tools of Linux
for s in L1 L2 LW; do L=$(losetup -fP --show $W/$s.raw); udevadm settle; sleep 1; echo "LINUX $s partition $(($(blockdev --getsize64 ${L}p1)/1048576)) MB"; if echo -n $P | cryptsetup open --key-file - ${L}p1 lk; then
    if [ $s = LW ]; then look 'LW (made smaller by Windows, this shows the damage)' /dev/mapper/lk 'nothing' ; else
      e2fsck -fy /dev/mapper/lk >/dev/null 2>&1; resize2fs /dev/mapper/lk 2>&1 | grep now; look "$s grown" /dev/mapper/lk 'the partition'
      resize2fs /dev/mapper/lk 200M 2>&1 | grep now; look "$s smaller" /dev/mapper/lk 200; fi; cryptsetup close lk; else echo "LINUX $s not opened"; fi; losetup -d $L; done
[ $R = 0 ] && [ $bad = 0 ]
