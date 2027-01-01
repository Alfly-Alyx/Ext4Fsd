#!/bin/bash
. $TOP/suites/vm.sh; DEBIAN_FRONTEND=noninteractive apt-get install -y cryptsetup-bin lvm2 xfsprogs >/dev/null || exit 1; bash mkdisk.sh $W 2>&1 | sed 's/^/linux: /'; [ -f made ] || exit 1
head -c 20000000 /dev/urandom > $W/UX.raw; truncate -s 500M $W/UX.raw; cp $W/UX.raw $W/UY.raw; cp $W/UX.raw $W/U0.raw   # other cards, without file system
D="V1 V2 V3 V4 V5 UV"; for s in $D UX UY; do sha256sum < $W/$s.raw > $s.sum; done
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 $TOP/suites/menu.ps1 $TOP/suites/luks/lib.ps1 FILES.txt VOLUMES.txt $SYS/extkey.dll"; EXTRA="-msg timestamp=on -D $W/usb.log -trace scsi_req_parsed -trace scsi_req_parsed_lba -trace scsi_req_build_sense" vm 45 $D; r=$?
python3 $PWD/trace.py $W/usb.log | head -200
python3 $PWD/diff.py $W/U0.raw $W/UV.raw $W/UY.raw $W/UX.raw
for s in V4 V5 UY; do [ "$(sha256sum < $W/$s.raw)" = "$(cat $s.sum)" ] && echo "OK   linux: $s not modified" || { echo "FAIL linux: $s was modified"; r=1; }; done
fsck() { e2fsck -fn $1 >fsck.txt 2>&1 && echo "OK   linux: $2 e2fsck" || { echo "FAIL linux: $2 e2fsck"; head -20 fsck.txt; r=1; }; }
for s in V1 V2; do l=$(losetup -fP --show $W/$s.raw); udevadm settle; cryptsetup open --key-file k1 ${l}p1 t; vgscan -qq; vgchange -ay -qq; udevadm settle
  for v in $([ $s = V1 ] && echo ubuntu-vg/ubuntu-lv || echo debian-vg/root debian-vg/home debian-vg/var); do fsck /dev/$v "$s $v"; done; vgchange -an -qq; cryptsetup close t; losetup -d $l; done; exit $r
