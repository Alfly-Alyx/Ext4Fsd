#!/bin/bash
# run.sh NAME TEST : prepares a Windows Server 2022 evaluation VM, then starts run.py
set -x; mkdir -p out; chmod a+rw /dev/kvm; export DEBIAN_FRONTEND=noninteractive
apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g imagemagick ovmf unzip tesseract-ocr >/dev/null || exit 1
W=/mnt/w; mkdir -p $W
case $2 in inode|slow|mediav|release) touch guest/verifier;; esac
if [ $2 = btrfs ]; then
  curl -sSL --retry 3 -o $W/b.zip https://github.com/maharmstone/btrfs/releases/download/v1.9/btrfs-1.9.zip; mkdir $W/b; unzip -q $W/b.zip -d $W/b; find $W/b -name '*.sys'
  cp $(find $W/b -ipath '*amd64*' -name btrfs.sys | head -1) guest/ || exit 1
fi
curl -sL --retry 3 -o $W/win.vhd 'https://go.microsoft.com/fwlink/p/?linkid=2195166&clcid=0x409&culture=en-us&country=us'
F=$(qemu-img info $W/win.vhd | sed -n 's/^file format: //p'); [ "$F" = raw ] && F=vpc
qemu-img convert -f $F -O raw $W/win.vhd $W/win.raw && rm $W/win.vhd || exit 1
L=$(losetup -fP --show $W/win.raw); P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1
mkdir m/t; cp guest/* sys/*.sys sys/test.cer m/t/; mkdir -p m/Windows/Panther; cp guest/unattend.xml m/Windows/Panther/; [ -d m/Windows/System32/Sysprep ] && cp guest/unattend.xml m/Windows/System32/Sysprep/
umount m; losetup -d $L; sync
fdisk -l $W/win.raw | grep -q "type: gpt" && cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd
set +x; python3 -u run.py $1 $2; R=$?
L=$(losetup -rfP --show $W/win.raw); ntfs-3g -o ro ${L}p${P##*p} m; ls -l m/Windows/Minidump m/Windows/MEMORY.DMP
echo PAGEFILE; head -c 128 m/pagefile.sys | xxd; ls -l m/pagefile.sys
[ -e out/hang ] && ls -l m/Windows/MEMORY.DMP && mkdir -p dump && zstd -q -T0 m/Windows/MEMORY.DMP -o dump/MEMORY.DMP.zst
for f in $(ls m/Windows/Minidump/*.dmp | head -2); do echo "DUMPBEGIN $(basename $f)"; xz -9 -c $f | base64 -w 4000; echo DUMPEND; done
umount m; losetup -d $L; exit $R
