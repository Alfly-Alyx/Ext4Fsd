#!/bin/bash
# run.sh NAME : prepares a Windows Server 2022 evaluation VM, then starts run.py
set -x; [ $1 = nodrv ] && rm -f sys/Ext2Fsd.sys # the same tests of NTFS without the driver
mkdir -p out; chmod a+rw /dev/kvm; export DEBIAN_FRONTEND=noninteractive
apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g imagemagick ovmf cryptsetup-bin e2fsprogs >/dev/null || exit 1
W=/mnt/w; mkdir -p $W
curl -sL --retry 3 -o $W/win.vhd 'https://go.microsoft.com/fwlink/p/?linkid=2195166&clcid=0x409&culture=en-us&country=us'
F=$(qemu-img info $W/win.vhd | sed -n 's/^file format: //p'); [ "$F" = raw ] && F=vpc
qemu-img convert -f $F -O raw $W/win.vhd $W/win.raw && rm $W/win.vhd || exit 1
L=$(losetup -fP --show $W/win.raw); P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1
mkdir m/t; cp guest/* sys/* m/t/; mkdir -p m/Windows/Panther; cp guest/unattend.xml m/Windows/Panther/; [ -d m/Windows/System32/Sysprep ] && cp guest/unattend.xml m/Windows/System32/Sysprep/
umount m; losetup -d $L; sync
fdisk -l $W/win.raw | grep -q "type: gpt" && cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd
set +x; modprobe dm-flakey; timeout -k 60 104m python3 -u run.py $1 "$2"; R=$?; pkill qemu; sleep 3
L=$(losetup -rfP --show $W/win.raw); ntfs-3g -o ro ${L}p${P##*p} m
ls -lh m/Windows/MEMORY.DMP && mkdir -p dump && zstd -q -T0 m/Windows/MEMORY.DMP -o dump/MEMORY.DMP.zst; ls -lh dump
umount m; losetup -d $L; exit $R
