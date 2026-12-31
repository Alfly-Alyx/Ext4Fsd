#!/bin/bash
# Windows 10 often stays at its logo when its setup starts. Which options of QEMU avoid this? Good = the setup writes to the disk.
D=/mnt/i; mkdir -p $D; grep -m1 'model name' /proc/cpuinfo; qemu-system-x86_64 --version | head -1; uname -r
curl -sL --retry 3 -o $D/w.iso 'https://go.microsoft.com/fwlink/p/?LinkID=2208844&clcid=0x409&culture=en-us&country=us'; ls -l $D/w.iso
genisoimage -quiet -J -r -o $D/cd.iso b/windows/cd
HV=hv_relaxed,hv_vapic,hv_spinlocks=0x1fff,hv_time
C=("-cpu host,pmu=off,$HV -smp 4" "-cpu host,pmu=off -smp 4" "-cpu host,pmu=off,$HV -smp 1" "-cpu host,pmu=off,$HV,hv_vpindex,hv_synic,hv_stimer -smp 4" "-cpu EPYC-Rome,$HV -smp 4" "-cpu host,pmu=off,$HV -smp 4,sockets=1,cores=4,threads=1")
for r in 1 2 3; do for i in ${!C[@]}; do rm -f $D/d.raw; truncate -s 40G $D/d.raw
  qemu-system-x86_64 -enable-kvm -machine pc ${C[$i]} -m 8G -drive if=ide,index=0,format=raw,file=$D/d.raw,cache=unsafe -drive if=ide,index=2,media=cdrom,file=$D/w.iso -drive if=ide,index=3,media=cdrom,file=$D/cd.iso -boot order=cd -nic none -vga std -display none -rtc base=localtime 2>$D/err &
  Q=$!; ok=stuck; for t in $(seq 1 30); do sleep 5; [ $(du -m $D/d.raw | cut -f1) -gt 20 ] && { ok="good after $((t*5)) s"; break; }; kill -0 $Q 2>/dev/null || { ok="ended: $(head -c 200 $D/err)"; break; }; done
  kill -9 $Q 2>/dev/null; wait $Q 2>/dev/null; echo "RESULT round $r | ${C[$i]} | $ok"; done; done
