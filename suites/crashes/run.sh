#!/bin/bash
# run.sh nofo|inode|... : one test of run.py, only mediav with Driver Verifier
set -x; mkdir -p out; chmod a+rw /dev/kvm; export DEBIAN_FRONTEND=noninteractive
apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g imagemagick ovmf tesseract-ocr >/dev/null || exit 1
W=/mnt/w; mkdir -p $W
cp --sparse=always ${BASE:-/mnt/base.raw} $W/win.raw || exit 1
L=$(losetup -fP --show $W/win.raw); udevadm settle; sleep 2; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1
mkdir m/t; [ $1 = mediav ] && touch guest/verifier; cp guest/* sys/Ext2Fsd.sys sys/test.cer $PK/nofo.sys m/t/
umount m; losetup -d $L; sync
fdisk -l $W/win.raw | grep -q "type: gpt" && cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd
set +x; python3 -u run.py driver $1; R=$?
L=$(losetup -rfP --show $W/win.raw); ntfs-3g -o ro ${L}p${P##*p} m
ls -lh m/Windows/MEMORY.DMP && mkdir -p dump && zstd -q -T0 m/Windows/MEMORY.DMP -o dump/MEMORY.DMP.zst; ls -lh dump
umount m; losetup -d $L; exit $R
