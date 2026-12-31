# verify.sh DIR : what Windows left, read by Linux
. ./vol.sh; D=$1; mkdir -p x h; bad=0; ck() { if [ "$2" = "$3" ]; then echo "OK   $1 = $2"; else echo "FAIL $1 = $2, expected $3"; bad=1; fi; }
look() { dec $2 || { echo "FAIL $1 can't be opened"; bad=1; return; }; e2fsck -fn $V > fsck.log 2>&1; r=$?; ck "linux: $1 e2fsck" $r 0; [ $r = 0 ] || head -8 fsck.log
  mount -t ext4 -o loop,ro,noload $V x || { echo "FAIL $1 mount"; bad=1; undec $2; return; }
  for s in sums.txt wsums.txt; do [ -f x/$s ] || { echo "$1 has no $s"; continue; }; ck "linux: $1 $s, files that differ" "$(cd x; sha256sum -c $s 2>/dev/null | grep -vc ': OK$')" 0; echo "$1 $s: $(wc -l < x/$s) files"; done
  [ -f x/big.bin ] && filefrag x/big.bin; umount x; undec $2; }
B=PBAD C=CBAD N=NEW; [ "${2:-}" = rw ] && B= C= N=
for n in HDD SSD SSD0 P2 P3 $B; do dd if=$D/$n.raw of=v.hc bs=1M skip=1 count=$(($(stat -c %s $D/$n.raw)/1048576-2)) status=none; look $n v.hc; done
[ "${2:-}" = full ] && { ck "linux: TRIM reached the SSD" $([ $(du -m $D/SSD.raw | cut -f1) -lt 250 ] && echo yes || echo no) yes; ck "linux: no TRIM without the option of VeraCrypt" $([ $(du -m $D/SSD0.raw | cut -f1) -gt 295 ] && echo yes || echo no) yes; }
echo "allocated MB: $(for n in HDD SSD SSD0; do echo -n "$n $(du -m $D/$n.raw | cut -f1) "; done)"
for n in LOCK LUKS; do ck "linux: $n not modified" "$(dd if=$D/$n.raw bs=1M skip=1 status=none | sha256sum)" "$(cat $n.sum)"; done
# after a removal: the journal is recovered, then the files that Windows announced as written must be there
pulled() { dec $2 || { echo "FAIL $1 can't be opened"; bad=1; return; }; cp $V p.img; undec $2; if [ $3 = 1 ]; then e2fsck -fy p.img > fsck.log 2>&1; r=$?; [ $r -lt 4 ] || bad=1; echo "linux: $1 e2fsck $r"; grep -v "^Pass\|recovering journal" fsck.log | head -5; mount -t ext4 -o loop p.img x; else ntfs-3g -o recover p.img x; fi || { echo "FAIL $1 mount"; bad=1; return; }
  python3 -I acks.py out/serial.log $1 x $3 || bad=1; umount x; }
for n in UEXT UNTFS; do dd if=$D/$n.raw of=v.hc bs=1M skip=1 count=$(($(stat -c %s $D/$n.raw)/1048576-2)) status=none; pulled $n v.hc $([ $n = UEXT ] && echo 1 || echo 0); done
L=$(losetup -rf --show -o 1048576 $D/UHOST.raw); ntfs-3g -o ro $L h; for n in VE VN; do cp h/$n.hc v.hc; pulled $n v.hc $([ $n = VE ] && echo 1 || echo 0); done; umount h; losetup -d $L
L=$(losetup -rf --show -o 1048576 $D/HOST.raw); ntfs-3g -o ro $L h; for n in C2 C3 C4 $C $N; do cp h/$n.hc v.hc; look $n v.hc; done; ck "linux: RO not modified" "$(sha256sum < h/RO.hc)" "$(cat ro.sum)"; umount h; losetup -d $L; exit $bad
