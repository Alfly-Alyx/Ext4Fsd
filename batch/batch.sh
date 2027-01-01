#!/bin/bash
# batch.sh PART : the tests of this part of plan.txt one after the other on this machine, each
# with its own new Windows. A test that fails or stops doesn't prevent the next ones.
export DEBIAN_FRONTEND=noninteractive; export B=${BASE:-/mnt}; C=$B/c; mkdir -p $C res dump; TOP=$PWD
URL='https://go.microsoft.com/fwlink/p/?linkid=2195166&clcid=0x409&culture=en-us&country=us'
command curl -sL --retry 3 -o $C/win.vhd "$URL" || exit 1
ls -lh $C/win.vhd; df -h / $B
# the run.sh of the tests download the disk of Windows: once is enough
curl() { case "$*" in *linkid=2195166*-o*|*-o*linkid=2195166*) local o; while [ $# -gt 0 ]; do [ "$1" = -o ] && o=$2; shift; done; cp $B/c/win.vhd "$o";; *) command curl "$@";; esac; }
export -f curl
clean() {
  cd "$TOP"; pkill qemu; sleep 3; pkill -9 qemu; for m in */m; do mountpoint -q "$m" && umount "$m"; done
  dmsetup remove_all -f >/dev/null 2>&1; losetup --raw -nO NAME,BACK-FILE | grep -F " $B/w/" | cut -d' ' -f1 | xargs -rn1 losetup -d; rm -rf "$B/w"
}
prepare() { # a new copy of the test, with the driver; ends in its directory
  cd "$TOP"; rm -rf "run-$dir"; cp -a "$dir" "run-$dir"; mkdir -p "run-$dir/sys"; cp all/common/* "all/$sys/"* "run-$dir/sys/" || { echo "$id : no driver" | tee -a res/summary; return 1; }
  cd "run-$dir"
  sed -i 's/for i in range(80):/for i in range(30):/' run.py # 15 minutes for the first start of Windows, it takes 2 to 4
  if [ $dir = journal ]; then rm -f stall-only; [[ $args = after* ]] && echo SHR4 SHR3 SHR2 APP4 APP3 APP2 CUT3 FUL3 LAT3 HOL3 > blocks-only; fi
  return 0
}
n=0; : > res/summary
while IFS='|' read -r part dir sys limit args; do
  [ "$part" = "$1" ] || continue
  n=$((n+1)); id=$n-$dir-$(echo "$args" | tr -cs 'A-Za-z0-9\n' '_' | cut -c1-40); clean
  echo "===== TEST $id, driver $sys ($(date -u +%H:%M))"
  again=; prepare || continue
  t=$SECONDS; eval "LIMIT=$limit timeout -k 120 $((limit+45))m bash run.sh $args" < /dev/null 2>&1 | tee "$TOP/res/$id.log"; r=${PIPESTATUS[0]}; clean
  if grep -q "^ *[0-9.]* END .*Windows did not start" "res/$id.log" && [ -z "$again" ]; then # stopped before the driver was installed: once more
    echo "$id : Windows did not start, once more"; mv "res/$id.log" "res/$id-nostart.log"; mkdir -p "res/$id-nostart"; cp -a "run-$dir/out/." "res/$id-nostart/" 2>/dev/null
    rm -rf "run-$dir"; again=1; prepare || continue; t=$SECONDS; eval "LIMIT=$limit timeout -k 120 $((limit+45))m bash run.sh $args" < /dev/null 2>&1 | tee "$TOP/res/$id.log"; r=${PIPESTATUS[0]}; clean
  fi
  echo "$id : exit $r, $(( (SECONDS-t)/60 )) min" | tee -a res/summary
  mkdir -p "res/$id"; cp -a "run-$dir/out/." "res/$id/" 2>/dev/null
  if ls "run-$dir"/dump/* >/dev/null 2>&1; then mkdir -p "dump/$id"; echo $sys > "dump/$id/driver"; echo $dir > "dump/$id/dir"; mv "run-$dir"/dump/* "dump/$id/"; fi
  rm -rf "run-$dir"; df -h / $B | tail -2
done < batch/plan.txt
echo "===== SUMMARY $1"; cat res/summary; find dump -type f
[ $n -gt 0 ] && ! grep -v ' exit 0,' res/summary
