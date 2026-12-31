#!/bin/bash
# run.sh NAME : prepares a Windows Server 2022 evaluation VM, then starts run.py
set -x; mkdir -p out; chmod a+rw /dev/kvm; export DEBIAN_FRONTEND=noninteractive
apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g imagemagick ovmf >/dev/null || exit 1
W=/mnt/w; mkdir -p $W
cp --sparse=always ${BASE:-/mnt/base.raw} $W/win.raw || exit 1
L=$(losetup -fP --show $W/win.raw); udevadm settle; sleep 2; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1
mkdir m/t; cp guest/* sys/Ext2Fsd.sys sys/test.cer m/t/
umount m; losetup -d $L; sync
fdisk -l $W/win.raw | grep -q "type: gpt" && cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd
set +x; python3 -u run.py $1; R=$?
L=$(losetup -rfP --show $W/win.raw); ntfs-3g -o ro ${L}p${P##*p} m
ls -lh m/Windows/MEMORY.DMP && mkdir -p dump && zstd -q -T0 m/Windows/MEMORY.DMP -o dump/MEMORY.DMP.zst; ls -lh dump
[ -d dump ] && mkdir -p /mnt/dumps/$1 && cp dump/* sys/Ext2Fsd.pdb /mnt/dumps/$1/
umount m; losetup -d $L; exit $R
