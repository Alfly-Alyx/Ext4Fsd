#!/bin/bash
# Which options of QEMU work for Windows on the machines with an AMD processor? boot.sh win10 : its setup often stays at its logo with
# hv_time and others; good = it writes to the disk. boot.sh win11 : blue screen 0x3B (rdpmc) at a restart without the hv_ options?
grep -m1 'model name' /proc/cpuinfo; qemu-system-x86_64 --version | head -1; uname -r; grep -q AMD /proc/cpuinfo || { echo 'RESULT not AMD, nothing tried'; exit 0; }
if [ $1 = win11 ]; then
  bash b/windows/install.sh win11 /mnt/base.raw || exit 1; export TOP=$PWD/b PK=/none SYS=/none
  for c in host,pmu=off,hv_relaxed host,pmu=off host,pmu=off,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff; do rm -rf /tmp/s; cp -r b/suites/boots /tmp/s; cp b/suites/vm.sh /tmp/vm.sh
    sed -i "s/-cpu host,pmu=off /-cpu $c /" b/suites/vm.sh; grep -q -- "-cpu $c " b/suites/vm.sh || echo 'FAIL option not set'
    (cd /tmp/s; bash run.sh none) > /tmp/o 2>&1; grep -v '^IMG' /tmp/o | tail -60; grep '^IMG notf' /tmp/o; echo "RESULT win11 | -cpu $c | $(grep -c ' boot [0-9]' /tmp/o) starts, blue screens: $(grep -c 'FAIL blue' /tmp/o), $(grep -q 'NOT FINISHED' /tmp/o && echo NOT FINISHED || echo finished)"; cp /tmp/vm.sh b/suites/vm.sh; done; exit 0; fi
D=/mnt/i; mkdir -p $D
curl -sL --retry 3 -o $D/w.iso 'https://go.microsoft.com/fwlink/p/?LinkID=2208844&clcid=0x409&culture=en-us&country=us'; ls -l $D/w.iso
genisoimage -quiet -J -r -o $D/cd.iso b/windows/cd
C=("-cpu host,pmu=off,hv_relaxed -smp 4" "-cpu host,pmu=off -smp 4" "-cpu host,pmu=off,hv_relaxed,hv_vapic,hv_spinlocks=0x1fff -smp 4" "-cpu host,pmu=off,hv_relaxed,hv_time -smp 4")
for r in 1 2 3 4 5 6; do for i in ${!C[@]}; do rm -f $D/d.raw; truncate -s 40G $D/d.raw
  qemu-system-x86_64 -enable-kvm -machine pc ${C[$i]} -m 8G -drive if=ide,index=0,format=raw,file=$D/d.raw,cache=unsafe -drive if=ide,index=2,media=cdrom,file=$D/w.iso -drive if=ide,index=3,media=cdrom,file=$D/cd.iso -boot order=cd -nic none -vga std -display none -rtc base=localtime 2>$D/err &
  Q=$!; ok=stuck; for t in $(seq 1 30); do sleep 5; [ $(du -m $D/d.raw | cut -f1) -gt 20 ] && { ok="good after $((t*5)) s"; break; }; kill -0 $Q 2>/dev/null || { ok="ended: $(head -c 200 $D/err)"; break; }; done
  kill -9 $Q 2>/dev/null; wait $Q 2>/dev/null; echo "RESULT round $r | ${C[$i]} | $ok"; done; done
