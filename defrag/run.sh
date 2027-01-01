#!/bin/bash
# run.sh NAME : prepares a Windows Server 2022 evaluation VM, then starts run.py
set -x; mkdir -p out; chmod a+rw /dev/kvm; export DEBIAN_FRONTEND=noninteractive
apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g imagemagick ovmf >/dev/null || exit 1
W=/mnt/w; mkdir -p $W
curl -sL --retry 3 -o $W/win.vhd 'https://go.microsoft.com/fwlink/p/?linkid=2195166&clcid=0x409&culture=en-us&country=us'
F=$(qemu-img info $W/win.vhd | sed -n 's/^file format: //p'); [ "$F" = raw ] && F=vpc
qemu-img convert -f $F -O raw $W/win.vhd $W/win.raw && rm $W/win.vhd || exit 1
L=$(losetup -fP --show $W/win.raw); udevadm settle; for i in {1..30}; do ls ${L}p* && break; sleep 1; done; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m; for i in {1..30}; do [ -b /dev/$P ] && break; sleep 1; done; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1
case $1 in freed0|grow0|long0|again0) cp sys/before.sys sys/Ext2Fsd.sys;; freed2|grow2|long2|again2) cp sys/master.sys sys/Ext2Fsd.sys;; esac # the driver without the correction, and the original one
mkdir m/t; cp guest/* sys/Ext2Fsd.sys sys/Ext2Defrag.exe sys/volformat.com sys/test.cer m/t/; mkdir -p m/Windows/Panther; cp guest/unattend.xml m/Windows/Panther/; [ -d m/Windows/System32/Sysprep ] && cp guest/unattend.xml m/Windows/System32/Sysprep/
umount m; losetup -d $L; sync
fdisk -l $W/win.raw | grep -q "type: gpt" && cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd
set +x; python3 -u run.py $1; R=$?; [ $1 = cut ] && python3 -u cuts.py $1
L=$(losetup -rfP --show $W/win.raw); ntfs-3g -o ro ${L}p${P##*p} m
ls -lh m/Windows/MEMORY.DMP && mkdir -p dump && zstd -q -T0 m/Windows/MEMORY.DMP -o dump/MEMORY.DMP.zst; ls -lh dump
umount m; losetup -d $L; exit $R
