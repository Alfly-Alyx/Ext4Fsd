#!/bin/bash
# run.sh original|fixed : tests the driver in a Windows Server 2022 evaluation VM
set -x; mkdir -p out; chmod a+rw /dev/kvm; ls -l /dev/kvm; df -h / /mnt /dev/shm; free -g | head -2
export DEBIAN_FRONTEND=noninteractive; apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g libext2fs-dev gcc socat imagemagick >/dev/null || exit 1
W=/mnt/w; mkdir -p $W
cp --sparse=always ${BASE:-/mnt/base.raw} $W/win.raw || exit 1
L=$(losetup -fP --show $W/win.raw); udevadm settle; sleep 2; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1; ls m m/Windows/Panther
gcc -w -O1 mkhigh.c -o mkhigh -lext2fs -lcom_err; bash -e mkbig.sh /dev/shm/E4BIG.raw | tail -1 || exit 1; mv bigdirs.txt guest/
mkdir m/t; cp guest/* sys/* m/t/; [ $1 != original ] && touch m/t/fixed
umount m; losetup -d $L; sync
for x in ext2:E2UNS ext3:E3UNS ext4-casefold:E4CF; do xz -dc disks/${x%:*}.raw.xz > $W/${x#*:}.raw; done
bash -e mkrun.sh $W/E4RUN.raw || exit 1
truncate -s 2050M $W/E2NEW.raw; echo '2048,4194304,7' | sfdisk -q $W/E2NEW.raw; L=$(losetup -f --show -o 1048576 --sizelimit $((2<<30)) $W/E2NEW.raw); mkfs.ext2 -q -F -L E2NEW -b 4096 -N 100000 $L; losetup -d $L
D=; i=0; for s in E4BIG E2UNS E3UNS E4CF E4RUN E2NEW; do f=$W/$s.raw; [ $s = E4BIG ] && f=/dev/shm/$s.raw; D="$D -drive if=none,id=d$i,format=raw,file=$f,cache=writeback -device ide-hd,bus=ahci.$i,drive=d$i,serial=$s"; i=$((i+1)); done
FW=; fdisk -l $W/win.raw | grep -q "type: gpt" && { apt-get install -y ovmf >/dev/null; cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd; FW="-drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd -drive if=pflash,format=raw,file=$W/v.fd"; }
qemu-system-x86_64 -enable-kvm -machine pc -cpu host,pmu=off,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_time -smp 4 -m 6G $FW -drive if=ide,index=0,format=raw,file=$W/win.raw,cache=unsafe -device ich9-ahci,id=ahci $D \
  -nic none -vga std -display none -serial file:out/serial.log -monitor unix:$W/mon,server,nowait -rtc base=localtime &
Q=$!; for t in $(seq 1 110); do sleep 30; grep -q ' FIN' out/serial.log 2>/dev/null && break; kill -0 $Q || break
  [ $((t%4)) = 0 ] && { echo "screendump $W/s.ppm" | socat - unix-connect:$W/mon >/dev/null; sleep 1; convert $W/s.ppm -resize 50% out/screen-$(printf %03d $t).png; tail -2 out/serial.log; }; done
echo "screendump $W/s.ppm" | socat - unix-connect:$W/mon >/dev/null; sleep 1; convert $W/s.ppm out/screen-end.png
sleep 5; echo quit | socat - unix-connect:$W/mon; sleep 3; kill -9 $Q; set +x
echo ==== serial; cat out/serial.log
for s in E2UNS E3UNS E4CF; do f=$W/$s.raw; dd if=$f of=$W/fs.img bs=1M skip=1 count=40 status=none; xz -c $W/fs.img > out/$s.img.xz; echo "==== $s"; e2fsck -fn $W/fs.img > out/$s.fsck 2>&1; echo "e2fsck $?, $(wc -l < out/$s.fsck) lines"; head -8 out/$s.fsck
  mkdir -p x; mount -o loop,ro,noload $W/fs.img x 2>/dev/null || mount -o loop,ro $W/fs.img x || continue
  n=0; b=0; while read -r l; do [ "$(cat "x/dir/$l" 2>/dev/null)" = "$l" ] && n=$((n+1)) || b=$((b+1)); done < guest/noms-win.txt; echo "Linux: $(ls x/dir | wc -l) entries, created by Windows and read by name: $n, wrong or missing: $b"; ls x/dir | grep -c '^ren_'; umount x; done
dd if=$W/E4RUN.raw of=$W/run.img bs=1M skip=1 conv=sparse status=none; echo ==== E4RUN; python3 run.py check $W/run.img; e2fsck -fn $W/run.img | tail -2
dd if=$W/E2NEW.raw of=$W/new.img bs=1M skip=1 conv=sparse status=none; echo ==== E2NEW; e2fsck -fn $W/new.img | tail -2; mount -o loop,ro $W/new.img x; echo "files $(find x -name 'f_*' | wc -l), empty $(find x -name 'f_*' -size 0 | wc -l)"; umount x
L=$(losetup -f --show -r -o 1048576 --sizelimit $((18<<40)) /dev/shm/E4BIG.raw); echo ==== E4BIG; e2fsck -fn $L | tail -4; losetup -d $L
grep -q ' FIN' out/serial.log
