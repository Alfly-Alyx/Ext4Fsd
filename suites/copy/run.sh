#!/bin/bash
# run.sh master|fixed : tests the driver in a Windows Server 2022 evaluation VM
mkdir -p out; chmod a+rw /dev/kvm
export DEBIAN_FRONTEND=noninteractive; apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g socat imagemagick acl attr libcap2-bin >/dev/null || exit 1
W=/mnt/w; mkdir -p $W
cp --sparse=always ${BASE:-/mnt/base.raw} $W/win.raw || exit 1
L=$(losetup -fP --show $W/win.raw); udevadm settle; sleep 2; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m x; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1
mkdir m/t; cp guest/* sys/* m/t/
umount m; losetup -d $L; sync
mk() { truncate -s 201M $W/$1.raw; echo '2048,409600,7' | sfdisk -q $W/$1.raw; L=$(losetup -f --show -o 1048576 --sizelimit 209715200 $W/$1.raw); shift; "$@" $L || exit 1; mount $L x && python3 mkdisk.py x || exit 1; umount x; e2fsck -fn $L | tail -1; losetup -d $L; }
mk E4 mkfs.ext4 -q -b 4096 -L E4; mk E2 mkfs.ext2 -q -b 1024 -I 128 -O ^dir_index -L E2
D=; i=0; for s in E4 E2; do D="$D -drive if=none,id=d$i,format=raw,file=$W/$s.raw,cache=writeback -device ide-hd,bus=ahci.$i,drive=d$i,serial=$s"; i=$((i+1)); done
FW=; fdisk -l $W/win.raw | grep -q "type: gpt" && { apt-get install -y ovmf >/dev/null; cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd; FW="-drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd -drive if=pflash,format=raw,file=$W/v.fd"; }
qemu-system-x86_64 -enable-kvm -machine pc -cpu host,pmu=off,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_time -smp 4 -m 6G $FW -drive if=ide,index=0,format=raw,file=$W/win.raw,cache=unsafe -device ich9-ahci,id=ahci $D \
  -nic none -vga std -display none -serial file:out/serial.log -monitor unix:$W/mon,server,nowait -rtc base=localtime &
Q=$!; for t in $(seq 1 100); do sleep 15; grep -q ' FIN' out/serial.log 2>/dev/null && break; kill -0 $Q || break; n=$(stat -c %s out/serial.log); [ $n = "$o" ] && same=$((same+1)) || same=0; o=$n; [ $same -ge 20 ] && { echo 'no output for 5 minutes'; break; }; done
echo "screendump $W/s.ppm" | socat - unix-connect:$W/mon >/dev/null; sleep 1; convert $W/s.ppm out/screen-end.png
sleep 5; echo quit | socat - unix-connect:$W/mon >/dev/null; sleep 3; kill -9 $Q 2>/dev/null
echo ==== serial; cat out/serial.log
for s in E4 E2; do echo "==== $s in Linux"; dd if=$W/$s.raw of=$W/fs.img bs=1M skip=1 status=none; e2fsck -fn $W/fs.img > $W/fsck.txt; wc -l $W/fsck.txt; head -40 $W/fsck.txt; mount -o loop,ro $W/fs.img x && python3 check.py x; umount x; done
grep -q ' FIN' out/serial.log
