#!/bin/bash
# run.sh NAME : run.py and cuts.py of ci/journal-test on a common Windows
set -x; mkdir -p out dump; chmod a+rw /dev/kvm; export DEBIAN_FRONTEND=noninteractive
apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g imagemagick ovmf >/dev/null || exit 1
W=/mnt/w; mkdir -p $W; cp --sparse=always ${BASE:-/mnt/base.raw} $W/win.raw || exit 1
bash $TOP/windows/inject.sh $W/win.raw guest/* sys/Ext2Fsd.sys sys/test.cer || exit 1
fdisk -l $W/win.raw | grep -q "type: gpt" && cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd
set +x; python3 -u run.py $1; R=$?; case $1 in short|ehci) ;; *) python3 -u cuts.py $1;; esac; rm -rf /dev/shm/cuts /dev/shm/d; exit $R
