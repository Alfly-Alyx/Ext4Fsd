#!/bin/bash
# windows/install.sh win10|win11|server OUT.raw : ready to use Windows disk (evaluation version), test signing on.
# Next: windows/inject.sh OUT.raw FILES... puts the suite in C:\t; its first.ps1 runs at the next start.
set -u; SAME=0 LAST=; OS=$1; RAW=$2; H=$(cd "$(dirname "$0")" && pwd); D=$(mktemp -d /mnt/inst.XXXX); mkdir -p out
case $OS in
  win10) U='https://go.microsoft.com/fwlink/p/?LinkID=2208844&clcid=0x409&culture=en-us&country=us';;
  win11) U='https://go.microsoft.com/fwlink/?LinkId=2382600&clcid=0x409&culture=en-us&country=us';;
  # Windows in French, to test the language of the installer
  win10fr) U='https://go.microsoft.com/fwlink/p/?LinkID=2208844&clcid=0x40c&culture=fr-fr&country=fr';;
  win11fr) U='https://go.microsoft.com/fwlink/?LinkId=2382602&clcid=0x409&culture=en-us&country=us';;
  *) echo "unknown system $OS"; exit 2;; esac
N=$(curl -sL --retry 3 -w '%{url_effective} %{time_total} s' -o $D/w.iso "$U"); echo "$N"; case $OS in *fr) [[ $N == *fr-fr* ]] || { echo 'this is not the French version'; exit 1; };; esac; ls -l $D/w.iso; file $D/w.iso | grep -q 'ISO 9660\|UDF' || exit 1
cp -r $H/cd $D/cd; case $OS in *fr) sed -i 's/en-US/fr-FR/g; s/Administrators/Administrateurs/g; s/\bAdministrator\b/Administrateur/g' $D/cd/autounattend.xml $D/cd/t/base.ps1;; esac
genisoimage -quiet -J -r -o $D/cd.iso $D/cd; truncate -s 40G $RAW
grep -m1 'model name' /proc/cpuinfo; HV=pmu=off,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_time
for try in 1 2; do rm -f $RAW; truncate -s 40G $RAW
qemu-system-x86_64 -enable-kvm -machine pc -cpu $(cat /mnt/cpu 2>/dev/null || echo host),$HV -smp 4 -m 8G -drive if=ide,index=0,format=raw,file=$RAW,cache=unsafe,discard=unmap \
  -drive if=ide,index=2,media=cdrom,file=$D/w.iso -drive if=ide,index=3,media=cdrom,file=$D/cd.iso -boot order=cd \
  -nic none -vga std -display none -serial file:$D/serial -monitor unix:$D/mon,server,nowait -rtc base=localtime &
Q=$!; mon() { echo "$1" | socat - unix-connect:$D/mon >/dev/null 2>&1; }
img() { mon "screendump $D/s.ppm"; sleep 1; convert $D/s.ppm -resize 640x -colorspace Gray -quality 30 $D/s.jpg && echo "IMG $OS-$1 $(base64 -w0 $D/s.jpg)"; }
for t in $(seq 1 360); do sleep 10; kill -0 $Q 2>/dev/null || break
  case $t in 6|18|36|60|90|120|150|180|210|240|270|300|330|360) img $((t*10))s;; esac
  # the installer of Windows 11 stayed on the same picture for an hour once: start again
  # on some machines Windows stays on its logo with all the features of the processor: the second try has less of them
  [ $try = 1 ] && [ $((t%6)) = 0 ] && [ $t -le 48 ] && { mon "screendump $D/g.ppm"; sleep 1; N=$(md5sum < $D/g.ppm); [ "$N" = "${LOGO:-}" ] && SEEN=$((SEEN+1)) || SEEN=0; LOGO=$N; [ $SEEN -ge 4 ] && [ ! -s $D/serial ] && { echo "stuck after $((t*10)) s"; echo Westmere,+aes,+popcnt,+ssse3 > /mnt/cpu; break; }; }
  [ $try = 1 ] && [ $((t%30)) = 0 ] && { mon "screendump $D/h.ppm"; sleep 1; N=$(md5sum < $D/h.ppm); [ "$N" = "$LAST" ] && SAME=$((SAME+1)) || SAME=0; [ $SAME -ge 3 ] && [ ! -s $D/serial ] && { echo "stuck after $((t*10)) s"; img stuck; break; }; LAST=$N; }; done
kill -0 $Q 2>/dev/null && [ $try = 1 ] && [ $t -lt 360 ] && { kill -9 $Q; wait $Q 2>/dev/null; continue; }; break; done
if kill -0 $Q 2>/dev/null; then echo 'the installation is not finished'; img end; kill -9 $Q; fi
echo "installation of $OS: $((t*10)) s"; tr -d '\r' < $D/serial; du -h $RAW; grep -q 'BASE READY' $D/serial; R=$?; rm -rf $D
# no suite may start from a Windows that crashed by itself
L=$(losetup -rfP --show $RAW); udevadm settle; sleep 2; M=$(mktemp -d); mount -t ntfs-3g -o ro /dev/$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1) $M
C=$(ls $M/Windows/MEMORY.DMP $M/Windows/Minidump/*.dmp 2>/dev/null); umount $M; losetup -d $L; [ "$C" ] && { echo "WINDOWS CRASHED during its own installation: $C"; exit 3; }; exit $R
