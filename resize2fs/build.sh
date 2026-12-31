#!/bin/sh
# build.sh EXT2FSCK_DIR OUT.exe : resize2fs for Windows, made like e2fsck.exe (study only). Ext2Fsck/build.sh x64 comes first.
set -e; H=$(cd "$(dirname "$0")" && pwd); T=$(cd "$1" && pwd); O=$(realpath -m "$2"); S=$T/build/e2fsprogs; G=x86_64-w64-mingw32-gcc; mkdir -p "$(dirname "$O")"
cd $T/build/x64; F="-O2 -include $T/compat/compat.h -idirafter $T/compat"
I="-DHAVE_CONFIG_H -I lib -I $S/lib -I $S/lib/ext2fs -I lib/ext2fs"
for f in main extent resize2fs sim_progress resource_track; do $G $F $I -I $S/resize -c $S/resize/$f.c -o resize/$f.o; done
$G -O2 $I -D_WIN32_WINNT=0x0600 -c $H/stubs.c -o resize/stubs.o
$G -static -s -Wl,--wrap=malloc,--wrap=open,--wrap=check_plausibility,--wrap=ext2fs_open_file,--wrap=ext2fs_get_device_size2 -o "$O" resize/*.o e2fsck/volume_io.o e2fsck/compat.o \
  lib/libsupport.a lib/libext2fs.a lib/libe2p.a lib/libblkid.a lib/libuuid.a lib/libcom_err.a -lws2_32 -lpthread
