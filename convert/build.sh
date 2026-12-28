#!/bin/bash
# build.sh EXT2KEY_DIR OUT_DIR : convert.exe and cli, the test programs of the conversion, for Windows and for Linux
set -e; K=$1; O=$2; H=$(cd "$(dirname "$0")" && pwd); mkdir -p $O; S="$K/luksconv.c $K/luks.c $K/argon2/argon2.c $K/argon2/core.c $K/argon2/encoding.c $K/argon2/ref.c $K/argon2/thread.c $K/argon2/blake2/blake2b.c"
x86_64-w64-mingw32-gcc -municode -static -O2 -Wall -D_WIN32_WINNT=0x0A00 -D__USE_MINGW_ANSI_STDIO=1 -I$K -I$K/argon2 -o $O/convert.exe $H/convert.c $K/luksdisk.c $S -lbcrypt
gcc -O2 -I$K -I$K/argon2 -I$H -o $O/cli $H/cli.c $S -lcrypto -lpthread
