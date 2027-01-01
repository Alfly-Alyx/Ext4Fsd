#!/bin/bash
# run.sh crypt : all, run.sh menu : only the menu (CM, CN) and BitLocker (FA, FT)
# conversion of volumes that already have files: C1 at once (its writes are logged, then cut everywhere), C2 with QEMU killed twice, CB and CO refused
. $TOP/suites/vm.sh; DEBIAN_FRONTEND=noninteractive apt-get install -y cryptsetup-bin gcc-mingw-w64-x86-64 libssl-dev git >/dev/null || exit 1
git clone -q --depth 1 -b feature/encryption "https://github.com/$GITHUB_REPOSITORY" /mnt/key || exit 1; git -C /mnt/key log -1 --format='key %h %s'
bash $TOP/convert/build.sh /mnt/key/Ext2Key $W/bin || exit 1; bash mkdisks.sh $W 2>&1 | sed 's/^/linux: /'; [ -f $W/CO.raw ] || exit 1
for s in FA FT; do truncate -s 402M $W/$s.raw; echo '2048,819200,7' | sfdisk -q $W/$s.raw; done; printf premier-mot1 > k; cp --sparse=always $W/C1.raw $W/C1.start; R=0
printf '. C:\\t\\note.ps1; . C:\\t\\driver.ps1\r\ntrap { Note "ERROR $_ line $($_.InvocationInfo.ScriptLineNumber)"; continue }\r\n. C:\\t\\lib.ps1\r\n' > guest/common.ps1
U=$DRV/uext.dll; [ -f $U ] || U=$PK/n116/uext.dll
FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 $TOP/suites/menu.ps1 $TOP/suites/luks/lib.ps1 FILES.txt $SYS/extkey.dll $U $PK/e2fsck.exe $PK/resize2fs.exe $W/bin/convert.exe"
eval "$(declare -f vm | sed -e 's#D="$D -drive if=none,id=d$i,format=raw,file=$W/$s.raw,cache=writeback$O -device#if [ $s$PHASE = C11 ]; then : >$W/$s.log; X="-blockdev driver=file,node-name=f$i,filename=$W/$s.raw -blockdev driver=raw,node-name=r$i,file=f$i -blockdev driver=file,node-name=l$i,filename=$W/$s.log -blockdev driver=blklogwrites,node-name=d$i,file=r$i,log=l$i,log-sector-size=512"; else X="-drive if=none,id=d$i,format=raw,file=$W/$s.raw,cache=writeback$O"; fi; D="$D $X -device#' \
  -e 's#\*" KEY "\*)#*" CUT") echo "host: power cut"; kill -9 $Q ;; &#')"
declare -f vm | grep -q blklogwrites && declare -f vm | grep -q 'power cut' || { echo 'ERROR vm not changed'; exit 1; }
dev() { losetup -f --show -o 1048576 --sizelimit $2 $W/$1.raw; }
state() { local l=$(dev $1 $2); echo "linux: $1 state $($W/bin/cli state $l), $3 expected"; [ "$($W/bin/cli state $l)" = $3 ] || { echo "FAIL $1 state"; R=1; }; losetup -d $l; }
C="C1 C2 CB CO"; P="1 2 3"; [ "$1" != menu ] || { C=; P=4; }
export PHASE; for PHASE in $P; do echo $PHASE > guest/phase.txt; vm 50 $C CM CN FA FT; r=$?
  case $PHASE in 4) R=$r;; 3) [ $r = 0 ] || R=1; state C2 1572864000 2;; *) state C2 1572864000 1;; esac
done
mkdir -p m; for s in ${C:+CB CO}; do l=$(dev $s 314572800); e2fsck -fn $l 2>&1 | tail -1 && mount -o ro $l m && (cd m && sha256sum -c --quiet ../FILES.txt) && echo "OK   linux: $s refused, all files right" || { echo "FAIL linux: $s"; R=1; }; umount m; losetup -d $l; done
for s in ${C:+"C1 314572800" "C2 1572864000"} "CM 419430400" "CN 314572800"; do set -- $s; l=$(dev $1 $2); cryptsetup luksDump $l | grep -iE 'version|cipher:|sector|pbkdf|offset|flags' | tr -s '\n\t ' ' '; echo
  cryptsetup open -d k $l t$1 && e2fsck -fn /dev/mapper/t$1 2>&1 && mount -o ro /dev/mapper/t$1 m && (cd m && sha256sum -c --quiet ../FILES.txt) && echo "OK   linux: $1 opened by cryptsetup, all files right" || { echo "FAIL linux: $1"; R=1; }; umount m; cryptsetup close t$1; losetup -d $l; done
[ "$C" ] || exit $R
# nothing that can be read without the key
python3 -I - $W/C1.start $W/C1.raw <<'P' || R=1
import sys; a, b = (open(f, 'rb').read()[1048576:] for f in sys.argv[1:]); s = {a[i:i + 512] for i in range(0, len(a), 512) if len(set(a[i:i + 512])) > 40}; n = sum(b[i:i + 512] in s for i in range(0, len(b), 512))
print('%s linux: %d old sectors, %d still readable' % ('FAIL' if n or not s else 'OK  ', len(s), n)); sys.exit(bool(n or not s))
P
python3 -I cuts.py $W/C1.start $W/C1.log 300 $W/bin/cli FILES.txt || R=1; exit $R
