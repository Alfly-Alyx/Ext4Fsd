set -e; mkdir -p src $1; for i in $(seq 200); do head -c $((i*900)) /dev/urandom > src/f$i; done; mkdir -p src/d; echo "bonjour ext" > src/d/hello.txt; (cd src; find . -type f | sort | xargs md5sum) > sums
mk() { n=$1; t=$2; truncate -s 251M $n.img; mke2fs -q -F -t ext4 -O ^metadata_csum_seed,^orphan_file$3 -d src $n.img 250M
  printf 'ZZZZ%.0s' $(seq 1024) | dd of=$n.img bs=4096 seek=$((251*256-1)) conv=notrunc status=none; debugfs -w -R 'sif /f7 links_count 9' $n.img
  truncate -s 253M $n.raw; [ $t = gpt ] && sgdisk -n1:2048:+251M -t1:0700 $n.raw >/dev/null || echo "2048,$((251*2048)),7" | sfdisk -q $n.raw; }
put() { dd if=$1.img of=$1.raw bs=1M seek=1 conv=notrunc status=none; mv $1.raw $D/$1.raw; r=0; e2fsck -fn $1.img >/dev/null 2>&1 || r=$?; echo "linux $1: $r"; }
D=$1
mk GPT gpt; put GPT; mk GPTFMT gpt; put GPTFMT; mk RO mbr ,quota; put RO; mk ROFMT mbr ,quota; put ROFMT; mk GUI gpt; put GUI
mk JNL mbr; debugfs -w -R 'feature needs_recovery' JNL.img
B=$(debugfs -R 'bmap <8> 0' JNL.img 2>/dev/null); echo "journal at $B"; dd if=/dev/zero of=JNL.img bs=4096 seek=$B count=1 conv=notrunc status=none; put JNL
