#!/bin/sh
#
# source.sh: makes the archive with the complete source code of e2fsck.exe
# and resize2fs.exe.
#
# The GNU General Public License requires that everybody who gets e2fsck.exe can
# also get its source code. So the archive must be offered for download in the
# same place as each installation program that contains e2fsck.exe. Run this
# directly after build.sh, in the same directory, for the files that go into the
# installation program.
#
# The result is Release/e2fsck-1.47.4-ext2fsd-src.tar.gz

set -e

NAME=e2fsck-1.47.4-ext2fsd-src
TOP=$(cd "$(dirname "$0")" && pwd)
SRC=$TOP/build/e2fsprogs
TMP=$TOP/build/source
DIR=$TMP/$NAME

COMMIT=$(sed -n 's/^COMMIT=//p' "$TOP/build.sh")
if [ ! -d "$SRC/.git" ] || [ ! -f "$TOP/Release/x64/e2fsck.exe" ]; then
    echo "run build.sh first" >&2
    exit 1
fi

rm -rf "$TMP"
mkdir -p "$DIR"
# from the commit, so without files that were made or changed later
git -C "$SRC" -c core.autocrlf=false archive --prefix=e2fsprogs/ \
    -o "$TMP/e2fsprogs.tar" $COMMIT
tar -x -C "$DIR" -f "$TMP/e2fsprogs.tar"
cp -R "$TOP/build.sh" "$TOP/source.sh" "$TOP/volume_io.c" "$TOP/resize.c" \
    "$TOP/remap.c" \
    "$TOP/compat" \
    "$TOP/licenses.txt" "$DIR"

{
    echo "e2fsck.exe and resize2fs.exe were built with \"./build.sh x64\" and \"./build.sh x86\"."
    echo "The same versions of these programs give the same files."
    echo
    echo "e2fsprogs: commit $COMMIT"
    for host in x86_64-w64-mingw32 i686-w64-mingw32; do
        $host-gcc --version 2>/dev/null | head -n 1 || true
        $host-ld --version 2>/dev/null | head -n 1 || true
    done
    if command -v dpkg-query >/dev/null; then
        (. /etc/os-release && echo "$PRETTY_NAME, packages:")
        dpkg-query -W -f '${Package} ${Version}\n' 'gcc-mingw-w64*' \
            'binutils-mingw-w64*' 'mingw-w64*' 2>/dev/null |
            grep ' [^ ]' || true
    fi
    echo
    echo "SHA-256:"
    (cd "$TOP/Release" && sha256sum x*/e2fsck.exe x*/resize2fs.exe)
} >"$DIR/BUILD-INFO.txt"

tar -C "$TMP" -cf "$TMP/$NAME.tar" --sort=name --owner=0 --group=0 --numeric-owner \
    --mtime="@$(git -C "$SRC" log -1 --format=%ct $COMMIT)" $NAME
gzip -9n <"$TMP/$NAME.tar" >"$TOP/Release/$NAME.tar.gz"
rm -rf "$TMP"

echo "$TOP/Release/$NAME.tar.gz"
