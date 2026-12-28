#!/bin/bash
cp pkg/Ext2Mgr.exe pkg/Ext2Mgr-new.exe; cp pkg/Ext2Srv.exe pkg/Ext2Srv-new.exe; cp $DRV/Ext2Fsd.sys $PK/redist/*.dll pkg/
set -x; mkdir -p out; chmod a+rw /dev/kvm
export DEBIAN_FRONTEND=noninteractive; apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g socat imagemagick gdisk genisoimage dosfstools mtools >/dev/null || exit 1
W=/mnt/w; mkdir -p $W src; echo bonjour > src/HELLO.TXT
genisoimage -quiet -J -R -V DVDTEST -o $W/cd.iso src
disk() { dd if=$W/$1.img of=$W/$1.raw bs=1M seek=1 conv=notrunc status=none; }
for n in nt:7 fat:c ext:83; do f=${n%:*}; truncate -s 60M $W/$f.img; truncate -s 64M $W/$f.raw; echo "2048,122880,${n#*:}" | sfdisk -q $W/$f.raw; done
mkntfs -q -F -Q -s 512 -p 2048 -H 255 -S 63 -L NTVOL $W/nt.img >/dev/null; ntfscp -f $W/nt.img src/HELLO.TXT HELLO.TXT; disk nt
mkfs.vfat -h 2048 -n FATVOL $W/fat.img >/dev/null; mcopy -i $W/fat.img src/HELLO.TXT ::; disk fat
mke2fs -q -F -t ext4 -O ^metadata_csum_seed,^orphan_file -L EXTVOL -d src $W/ext.img; disk ext
cp --sparse=always ${BASE:-/mnt/base.raw} $W/win.raw || exit 1
L=$(losetup -fP --show $W/win.raw); udevadm settle; sleep 2; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1
mkdir m/t; cp guest/* pkg/* m/t/; echo $1 > m/t/version.txt
umount m; losetup -d $L; sync
FW=; fdisk -l $W/win.raw | grep -q "type: gpt" && { apt-get install -y ovmf >/dev/null; cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd; FW="-drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd -drive if=pflash,format=raw,file=$W/v.fd"; }
qemu-system-x86_64 -enable-kvm -machine pc -cpu host,pmu=off,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_time -smp 4 -m 6G $FW -drive if=ide,index=0,format=raw,file=$W/win.raw,cache=unsafe \
  -drive if=none,id=cd0,media=cdrom,format=raw,file=$W/cd.iso -device "ide-cd,bus=ide.1,drive=cd0,model=HL-DT-ST DVDRAM GH24NSD1" \
  -device ich9-ahci,id=ahci -drive if=none,id=d0,format=raw,file=$W/nt.raw -device ide-hd,bus=ahci.0,drive=d0,serial=NT \
  -drive if=none,id=d1,format=raw,file=$W/fat.raw -device ide-hd,bus=ahci.1,drive=d1,serial=FAT \
  -drive if=none,id=d2,format=raw,file=$W/ext.raw -device ide-hd,bus=ahci.2,drive=d2,serial=EXT \
  -nic none -vga std -display none -serial file:out/serial.log -monitor unix:$W/mon,server,nowait -rtc base=localtime &
Q=$!; set +x; mon() { echo "$1" | socat -t2 - unix-connect:$W/mon | tr -d '\r' | grep -iv '^QEMU\|^(qemu)' | cut -c1-200; }
shot() { mon "screendump $W/s.ppm" >/dev/null; sleep 1; convert $W/s.ppm out/$1.png; }
n=0; idle=0; for t in $(seq 1 1100); do sleep 1.5; kill -0 $Q || break
  T=$(wc -l < out/serial.log 2>/dev/null || echo 0)
  idle=$((idle+1)); [ $n -lt $T ] && idle=0; [ $idle -gt 160 ] && { echo STALLED; break; }
  while [ $n -lt $T ]; do n=$((n+1)); l=$(sed -n ${n}p out/serial.log | tr -d '\r'); echo "$l"
    case "$l" in *" SHOT "*) shot ${l##* SHOT };; *" KEY "*) mon "sendkey ${l##* KEY }" >/dev/null;; *" MON "*) mon "${l##* MON }";; esac; done
  grep -q ' FIN' out/serial.log 2>/dev/null && break; [ $((t%80)) = 0 ] && shot time-$t; done
shot end; mon quit; sleep 3; kill -9 $Q 2>/dev/null
for f in out/*.png; do convert $f -colors 32 -strip $W/i.png; echo "IMG $(basename $f .png) $(base64 -w0 $W/i.png)"; done
grep -q ' FIN' out/serial.log && ! grep -q 'FAIL\|TIMEOUT\|ERROR' out/serial.log
