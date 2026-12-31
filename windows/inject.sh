#!/bin/bash
# windows/inject.sh DISK.raw FILES... : copies the files of a test suite to C:\t
RAW=$1; shift; L=$(losetup -fP --show $RAW); udevadm settle; sleep 2; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1); M=$(mktemp -d)
ntfs-3g -o remove_hiberfile /dev/$P $M || { losetup -d $L; exit 1; }
mkdir -p $M/t; cp --sparse=never "$@" $M/t/; R=$?; umount $M; losetup -d $L; sync; exit $R
