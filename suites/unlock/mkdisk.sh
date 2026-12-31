# mkdisk.sh DIR : volumes made by the program "fscrypt" of Linux. KEYS: two passphrases and a raw key. PLAIN: no encrypted directory
set -e; D=$1; mkdir -p $D m
disk() { truncate -s 60M fs.img; mkfs.ext4 -q -F -L $1 -O $2^metadata_csum_seed,^orphan_file fs.img; mount -o loop fs.img m; }
part() { truncate -s 62M $D/$1.raw; echo '2048,122880,7' | sfdisk -q $D/$1.raw; dd if=fs.img of=$D/$1.raw bs=1M seek=1 conv=notrunc status=none; rm fs.img; }
fscrypt setup --force --quiet --all-users </dev/null || true
disk KEYS encrypt,; fscrypt setup m --quiet --all-users || fscrypt setup m --quiet; mkdir m/un m/deux m/brut m/normal
echo -n 'ext-test42' | fscrypt encrypt m/un --source=custom_passphrase --name=un --quiet; echo -n 'autre-mot7' | fscrypt encrypt m/deux --source=custom_passphrase --name=deux --quiet; head -c 32 /dev/urandom > raw.key; fscrypt encrypt m/brut --source=raw_key --name=brut --key=raw.key --quiet
for d in un deux brut normal; do for i in $(seq 20); do head -c $((i*7001)) /dev/urandom > "m/$d/fichier é $i.bin"; done; done; sync; (cd m; find un deux brut normal -type f | xargs -d '\n' sha256sum) > KEYS.txt; ls -lR m/.fscrypt; umount m; part KEYS
disk PLAIN ''; echo bonjour > m/a.txt; umount m; part PLAIN
