#!/bin/bash
# run.sh original|fixed : tests the driver in a Windows Server 2022 evaluation VM
set -x; mkdir -p out; chmod a+rw /dev/kvm; ls -l /dev/kvm; df -h / /mnt /dev/shm; free -g | head -2
export DEBIAN_FRONTEND=noninteractive; apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g attr socat imagemagick >/dev/null || exit 1
W=/mnt/w; mkdir -p $W
for u in 'https://go.microsoft.com/fwlink/p/?linkid=2195166&clcid=0x409&culture=en-us&country=us' 'https://go.microsoft.com/fwlink/p/?LinkID=2195334&clcid=0x409&culture=en-us&country=US'; do curl -sIL "$u" | grep -i "^HTTP\|^location\|content-length"; done
curl -sL --retry 3 -o $W/win.vhd 'https://go.microsoft.com/fwlink/p/?linkid=2195166&clcid=0x409&culture=en-us&country=us'
ls -lh $W; file $W/win.vhd; qemu-img info $W/win.vhd || exit 1
F=$(qemu-img info $W/win.vhd | sed -n 's/^file format: //p'); [ $F = raw ] && F=vpc
time qemu-img convert -f $F -O raw $W/win.vhd $W/win.raw && rm $W/win.vhd; fdisk -l $W/win.raw
L=$(losetup -fP --show $W/win.raw); P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1; ls m m/Windows/Panther
mkdir m/t; cp guest/* sys/* m/t/; [ $1 != original ] && touch m/t/fixed; mkdir -p m/Windows/Panther; cp guest/unattend.xml m/Windows/Panther/unattend.xml; [ -d m/Windows/System32/Sysprep ] && cp guest/unattend.xml m/Windows/System32/Sysprep/unattend.xml
umount m; losetup -d $L; sync
bash -e mktree.sh $W/LNK4.raw LNK4 -O ^metadata_csum_seed,^orphan_file || exit 1; bash -e mktree.sh $W/LNK3.raw LNK3 -O ^metadata_csum_seed,^orphan_file,^extents,^64bit,^metadata_csum,^flex_bg,^huge_file,^dir_nlink,^extra_isize -I 128 || exit 1
D=; i=0; for s in LNK4 LNK3; do f=$W/$s.raw; D="$D -drive if=none,id=d$i,format=raw,file=$f,cache=writeback -device ide-hd,bus=ahci.$i,drive=d$i,serial=$s"; i=$((i+1)); done
FW=; fdisk -l $W/win.raw | grep -q "type: gpt" && { apt-get install -y ovmf >/dev/null; cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd; FW="-drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd -drive if=pflash,format=raw,file=$W/v.fd"; }
qemu-system-x86_64 -enable-kvm -machine pc -cpu host -smp 4 -m 6G $FW -drive if=ide,index=0,format=raw,file=$W/win.raw,cache=unsafe -device ich9-ahci,id=ahci $D \
  -nic none -vga std -display none -serial file:out/serial.log -monitor unix:$W/mon,server,nowait -rtc base=localtime &
Q=$!; for t in $(seq 1 60); do sleep 30; grep -q ' FIN' out/serial.log 2>/dev/null && break; kill -0 $Q || break
  [ $((t%4)) = 0 ] && { echo "screendump $W/s.ppm" | socat - unix-connect:$W/mon >/dev/null; sleep 1; convert $W/s.ppm -resize 50% out/screen-$(printf %03d $t).png; tail -2 out/serial.log; }; done
echo "screendump $W/s.ppm" | socat - unix-connect:$W/mon >/dev/null; sleep 1; convert $W/s.ppm out/screen-end.png
sleep 5; echo quit | socat - unix-connect:$W/mon; sleep 3; kill -9 $Q; set +x
echo ==== serial; cat out/serial.log
for s in LNK4 LNK3; do echo "==== $s"; bash check.sh $W/$s.raw; done
grep -q ' FIN' out/serial.log
