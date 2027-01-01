#!/bin/bash
# run.sh NAME : prepares a Windows Server 2022 evaluation VM, then starts run.py
set -x; mkdir -p out; chmod a+rw /dev/kvm; export DEBIAN_FRONTEND=noninteractive
apt-get update >/dev/null; apt-get install -y qemu-system-x86 qemu-utils ntfs-3g imagemagick ovmf >/dev/null || exit 1
W=/mnt/w; mkdir -p $W
curl -sL --retry 3 -o $W/win.vhd 'https://go.microsoft.com/fwlink/p/?linkid=2195166&clcid=0x409&culture=en-us&country=us'
F=$(qemu-img info $W/win.vhd | sed -n 's/^file format: //p'); [ "$F" = raw ] && F=vpc
qemu-img convert -f $F -O raw $W/win.vhd $W/win.raw && rm $W/win.vhd || exit 1
# QEMU with a USB key that does not answer when asked (key.py)
if [ -f stall-only ]; then
  sed -i 's/^Types: deb$/Types: deb deb-src/' /etc/apt/sources.list.d/ubuntu.sources; apt-get update >/dev/null
  apt-get install -y libglib2.0-dev libpixman-1-dev ninja-build python3-venv flex bison meson pkg-config dpkg-dev >/dev/null || exit 1
  mkdir -p $W/src; (cd $W/src && apt-get source --download-only qemu && tar xJf qemu_*.orig.tar.xz --one-top-level=q --strip-components=1) || exit 1
  python3 key.py $W/src/q || exit 1; sed -i 's/^if unpack_edk2_blobs$/if false/' $W/src/q/pc-bios/meson.build
  (cd $W/src/q && ./configure --python=/usr/bin/python3 --prefix=/usr --target-list=x86_64-softmmu --enable-kvm --disable-install-blobs --disable-docs --disable-tools --disable-werror --firmwarepath=/usr/share/qemu:/usr/share/seabios:/usr/lib/ipxe/qemu >/dev/null && ninja -C build qemu-system-x86_64 | tail -1 && cp build/qemu-system-x86_64 /usr/bin/qemu-key) || exit 1
  rm -rf $W/src
fi
L=$(losetup -fP --show $W/win.raw); udevadm settle; sleep 3; P=$(lsblk -bnro NAME,SIZE ${L}p* | sort -k2 -n | tail -1 | cut -d' ' -f1)
mkdir -p m; ntfs-3g -o remove_hiberfile /dev/$P m || exit 1
mkdir m/t; cp guest/* sys/Ext2Fsd.sys sys/test.cer m/t/; mkdir -p m/Windows/Panther; cp guest/unattend.xml m/Windows/Panther/; [ -d m/Windows/System32/Sysprep ] && cp guest/unattend.xml m/Windows/System32/Sysprep/
umount m; losetup -d $L; sync
fdisk -l $W/win.raw | grep -q "type: gpt" && cp /usr/share/OVMF/OVMF_VARS_4M.fd $W/v.fd
set +x; timeout -k 60 ${LIMIT:-80}m python3 -u run.py $1; R=$?; pkill qemu; sleep 3; [ -f stall-only ] || [[ $1 = mapold || $1 = pulls || $1 = aim* ]] || python3 -u cuts.py $1
L=$(losetup -rfP --show $W/win.raw); ntfs-3g -o ro ${L}p${P##*p} m
ls -lh m/Windows/MEMORY.DMP && mkdir -p dump && zstd -q -T0 m/Windows/MEMORY.DMP -o dump/MEMORY.DMP.zst; ls -lh dump
umount m; losetup -d $L; exit $R
