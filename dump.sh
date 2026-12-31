#!/bin/bash
# dump.sh LABEL VERSION : after a suite that failed. If Windows crashed, the dump is still in its page file: lets Windows
# write it to a file at the next start, then keeps it in /mnt/dumps with the symbols of the driver.
[ -f /mnt/w/win.raw ] || exit 0
M=$(mktemp -d); un() { umount $M; losetup -d $L; sync; }
mnt() { L=$(losetup -fP --show /mnt/w/win.raw); udevadm settle; sleep 2; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
  ntfs-3g -o remove_hiberfile /dev/$P $M 2>/dev/null || { ntfsfix -d /dev/$P >/dev/null; ntfs-3g -o remove_hiberfile /dev/$P $M; }; }   # after a crash the journal isn't clean
files() { ls $M/Windows/MEMORY.DMP $M/Windows/Minidump/*.dmp 2>/dev/null; }
mnt; mountpoint -q $M || { losetup -d $L; exit 0; }
H=$(head -c 8 $M/pagefile.sys | tr -d '\0'); D=$(files); rm -f $M/t/go.ps1; echo "page file starts with '$H', dumps: ${D:-none}"; [ "$H" != PAGEDU64 ] || echo "stop code $(od -An -tx4 -j56 -N4 $M/pagefile.sys), parameters$(od -An -tx8 -w32 -j64 -N32 $M/pagefile.sys)"; un
[ "$H" = PAGEDU64 ] || [ "$D" ] || exit 0; echo "##### WINDOWS CRASHED in $1"
if [ "$H" = PAGEDU64 ]; then
  timeout 420 qemu-system-x86_64 -enable-kvm -machine pc -cpu host,pmu=off,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_time -smp 4 -m 6G -drive if=ide,index=0,format=raw,file=/mnt/w/win.raw,cache=unsafe -nic none -vga std -display none -serial null -monitor none; fi
mnt; O=/mnt/dumps/$1; mkdir -p $O; for f in $(files); do zstd -q -T0 $f -o $O/$(basename $f).zst; done; cp $TOP/pkg/$2/Ext2Fsd.pdb $TOP/pkg/$2/commit.txt $O; un; ls -l $O; exit 0
