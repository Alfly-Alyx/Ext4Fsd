# sourced: vm MINUTES SERIAL... : injects guest/ and $FILES in a fresh Windows, starts it with the disks $W/SERIAL.raw,
# prints its log, does what it asks (KEY k, SHOT name), returns 0 if the suite reached FIN.   NET=1 : with Internet
W=${W:-/mnt/w}; mkdir -p $W out
vm() { local min=$1; shift; local D= i=0 Q n=0 l t NIC=none
  cp --sparse=always ${BASE:-/mnt/base.raw} $W/win.raw || return 1; bash $TOP/windows/inject.sh $W/win.raw guest/* $FILES || return 1
  for s in "$@"; do local O= P=; case $s in SSD*) O=,discard=unmap P=,rotation_rate=1;; esac
    # U... : USB disk, that the suite can pull out with the message "PULL serial"
    case $s in U*) case $D in *qemu-xhci*) ;; *) D="$D -device qemu-xhci,id=xhci,p2=8,p3=8";; esac; D="$D -drive if=none,id=d$s,format=raw,file=$W/$s.raw,cache=writeback -device usb-storage,bus=xhci.0,id=$s,drive=d$s,serial=$s,removable=on"; continue;; esac
    [ $((i%6)) = 0 ] && D="$D -device ich9-ahci,id=ahci$((i/6))"; D="$D -drive if=none,id=d$i,format=raw,file=$W/$s.raw,cache=writeback$O -device ide-hd,bus=ahci$((i/6)).$((i%6)),drive=d$i,serial=$s$P"; i=$((i+1)); done
  [ "${NET:-}" ] && NIC=user,model=e1000e; rm -f out/serial.log
  qemu-system-x86_64 -enable-kvm -machine pc -cpu host,pmu=off -smp 4 -m 6G -drive if=ide,index=0,format=raw,file=$W/win.raw,cache=unsafe $D \
    ${EXTRA:-} -nic $NIC -vga std -display none -serial file:out/serial.log -monitor unix:$W/mon,server,nowait -rtc base=localtime & Q=$!
  mon() { echo "$1" | socat - unix-connect:$W/mon >/dev/null 2>&1; }
  img() { mon "screendump $W/s.ppm"; sleep 1; convert $W/s.ppm -resize 800x -colorspace Gray -quality 35 $W/s.jpg && echo "IMG $1 $(base64 -w0 $W/s.jpg)"; }
  # Windows doesn't answer any more: where are its processors, then an interrupt that makes it stop with the code 0x80, for dump.sh
  frozen() { kill -0 $Q 2>/dev/null || return; grep -q " MON nmi" out/serial.log && return; for t in 1 2 3; do echo "info registers -a" | timeout 5 socat - unix-connect:$W/mon | tr -d '\r' | grep -oE "(RIP|CR3)=[0-9a-f]+|CPU#[0-9]+" | tr '\n' ' '; echo; sleep 1; done; mon nmi; sleep 20; img nmi; sleep 100; }
  # "DU serial": how much of the disk is really stored, less after a TRIM
  # "CUT serial.number": what the disk would have if the power failed now, in serial.number.cut.raw
  cut_() { mon stop; sleep 1; cp --sparse=always $W/${1%.*}.raw $W/$1.cut.raw; mon cont; echo "CUT DONE $1"; }
  for t in $(seq 1 $((min*30))); do sleep 2; kill -0 $Q 2>/dev/null || break
    while [ $n -lt $(wc -l < out/serial.log 2>/dev/null || echo 0) ]; do n=$((n+1)); l=$(sed -n ${n}p out/serial.log | tr -d '\r'); echo "$l"
      case "$l" in *" SHOT "*) img ${l##* SHOT };; *" PULL "*) mon "device_del ${l##* PULL }"; echo "PULLED ${l##* PULL }";; *" MON "*) mon "${l##* MON }";; *" DU "*) echo "DU ${l##* DU } $(du -k $W/${l##* DU }.raw | cut -f1) KB";; *" CUT "*) cut_ ${l##* CUT };; *" KEY "*) mon "sendkey ${l##* KEY }";; esac; done
    grep -q ' FIN' out/serial.log 2>/dev/null && break; grep -q ' MON nmi' out/serial.log 2>/dev/null && { sleep 90; break; }; done
  sleep 3; grep -q ' FIN' out/serial.log 2>/dev/null; local r=$?; [ $r = 0 ] || { echo "NOT FINISHED"; img notfinished; frozen; }
  mon quit; sleep 3; kill -9 $Q 2>/dev/null; wait $Q 2>/dev/null; [ $r = 0 ] && rm -f $W/win.raw; return $r; }
