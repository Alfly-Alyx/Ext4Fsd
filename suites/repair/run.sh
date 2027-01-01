#!/bin/bash
set -x; mkdir -p out; chmod a+rw /dev/kvm
export DEBIAN_FRONTEND=noninteractive; apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g socat imagemagick gdisk >/dev/null || exit 1
W=/mnt/w; mkdir -p $W; bash mkdisks.sh $W || exit 1
cp --sparse=always ${BASE:-/mnt/base.raw} $W/win.raw || exit 1
L=$(losetup -fP --show $W/win.raw); udevadm settle; sleep 2; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1
mkdir m/t; cp guest/* pkg/* $TOP/suites/dialogs.ps1 $TOP/suites/place.ps1 m/t/
[ "$1" = limited ] && touch m/t/limited.txt
umount m; losetup -d $L; sync
D=; i=0; for s in GPT GPTFMT RO ROFMT JNL GUI; do D="$D -drive if=none,id=d$i,format=raw,file=$W/$s.raw,cache=writeback -device ide-hd,bus=ahci.$i,drive=d$i,serial=$s"; i=$((i+1)); done
FW=; fdisk -l $W/win.raw | grep -q "type: gpt" && { apt-get install -y ovmf >/dev/null; cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd; FW="-drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd -drive if=pflash,format=raw,file=$W/v.fd"; }
qemu-system-x86_64 -enable-kvm -machine pc -cpu host,pmu=off -smp 4 -m 6G $FW -drive if=ide,index=0,format=raw,file=$W/win.raw,cache=unsafe -device ich9-ahci,id=ahci $D \
  -usb -device usb-tablet -nic none -vga std -display none -serial file:out/serial.log -monitor unix:$W/mon,server,nowait -qmp unix:$W/qmp,server,nowait -rtc base=localtime &
Q=$!; set +x; mon() { echo "$1" | socat - unix-connect:$W/mon >/dev/null; }
# mouse_move of the monitor is relative, a tablet ignores it
ev() { echo "{\"execute\":\"input-send-event\",\"arguments\":{\"events\":[$1]}}"; sleep 0.3; }
btn() { ev "{\"type\":\"btn\",\"data\":{\"button\":\"left\",\"down\":$1}}"; }
click() { (echo '{"execute":"qmp_capabilities"}'; ev "{\"type\":\"abs\",\"data\":{\"axis\":\"x\",\"value\":$1}},{\"type\":\"abs\",\"data\":{\"axis\":\"y\",\"value\":$2}}"; btn true; btn false) | socat - unix-connect:$W/qmp | grep error; }
shot() { mon "screendump $W/s.ppm"; sleep 1; convert $W/s.ppm out/$1.png; }
n=0; for t in $(seq 1 900); do sleep 2; kill -0 $Q || break
  T=$(wc -l < out/serial.log 2>/dev/null || echo 0)
  while [ $n -lt $T ]; do n=$((n+1)); l=$(sed -n ${n}p out/serial.log | tr -d '\r'); echo "$l"
    case "$l" in *" SHOT "*) shot ${l##* SHOT };; *" KEY "*) mon "sendkey ${l##* KEY }";; *" CLICK "*) click ${l##* CLICK };; esac; done
  grep -q ' FIN' out/serial.log 2>/dev/null && break; [ $((t%60)) = 0 ] && shot time-$t; done
shot end; sleep 5; mon quit; sleep 3; kill -9 $Q 2>/dev/null
echo ==== shots; for f in setup uac uac2 question console manager tools refused mgrcheck mgrconsole explorer uninstall uninstalled uninstalled2 end; do [ -f out/$f.png ] || continue; convert out/$f.png -colorspace Gray -quality 45 $W/$f.jpg; echo "IMG $f $(base64 -w0 $W/$f.jpg)"; done
for s in GPT GPTFMT RO ROFMT JNL GUI; do dd if=$W/$s.raw of=$W/fs.img bs=1M skip=1 count=251 status=none; r=0; e2fsck -fn $W/fs.img > out/$s.fsck 2>&1 || r=$?; echo "== $s: e2fsck $r, $(blkid -o value -s TYPE $W/fs.img)"; [ $r = 0 ] || head -12 out/$s.fsck
  [ "$1$s" = limitedGUI ] && [ $r != 0 ] && echo "FAIL not repaired by the limited account" | tee -a out/serial.log
  mkdir -p x; mount -o loop,ro $W/fs.img x || continue; echo "files ok $(cd x; md5sum -c ../sums 2>/dev/null | grep -c OK), w.txt $(cat x/w.txt 2>/dev/null)"; umount x; done
grep -q ' FIN' out/serial.log && ! grep -q 'FAIL\|TIMEOUT\|ERROR' out/serial.log
