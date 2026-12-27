#!/bin/bash
# dump.sh LABEL VERSION : after a suite that failed. If Windows crashed, the dump is still in its page file: lets Windows
# write it to MEMORY.DMP at the next start, then keeps it in /mnt/dumps with the symbols of the driver.
[ -f /mnt/w/win.raw ] || exit 0
M=$(mktemp -d); mnt() { L=$(losetup -fP --show /mnt/w/win.raw); udevadm settle; sleep 2; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1); ntfs-3g -o remove_hiberfile /dev/$P $M; }; un() { umount $M; losetup -d $L; sync; }
mnt; H=$(head -c 8 $M/pagefile.sys 2>/dev/null | tr -d '\0'); D=$(stat -c %s $M/Windows/MEMORY.DMP 2>/dev/null); rm -f $M/t/go.ps1; echo "page file starts with '$H', MEMORY.DMP ${D:-none}"; un
[ "$H" = PAGEDU64 ] || [ "$D" ] || exit 0; echo "##### WINDOWS CRASHED in $1"
if [ "$H" = PAGEDU64 ]; then
  timeout 300 qemu-system-x86_64 -enable-kvm -machine pc -cpu host -smp 4 -m 6G -drive if=ide,index=0,format=raw,file=/mnt/w/win.raw,cache=unsafe -nic none -vga std -display none -serial null -monitor none; fi
mnt; O=/mnt/dumps/$1; mkdir -p $O; zstd -q -T0 $M/Windows/MEMORY.DMP -o $O/MEMORY.DMP.zst && cp $TOP/pkg/$2/Ext2Fsd.pdb $TOP/pkg/$2/commit.txt $O; un; ls -l $O; exit 0
