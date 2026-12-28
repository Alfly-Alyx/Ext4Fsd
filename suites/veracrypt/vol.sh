# sourced: encrypted volumes made and read on Linux, without the device mapper
PW=ext-test-0123456789-abcdef; VCO="-t --non-interactive --password $PW --pim 1 --keyfiles= --filesystem none"
# enc PLAIN.img VOLUME SIZE_MB : a VeraCrypt volume with the content of PLAIN.img (none: '-')
enc() { veracrypt -t --create $2 --size ${3}M --password $PW --pim 1 --encryption AES --hash sha512 --filesystem none --volume-type normal --keyfiles= --random-source /dev/urandom --non-interactive >/dev/null || return 1
  [ "$1" = - ] && return 0; dec $2 rw && dd if=$1 of=$V bs=1M conv=notrunc status=none; undec $2; }
# dec VOLUME [rw] : opens it, $V is the decrypted content
dec() { local o=nokernelcrypto; [ "${2:-}" = rw ] || o=$o,readonly; veracrypt $VCO --protect-hidden no --slot 1 -m $o $1 || return 1; V=$(ls -d /tmp/.veracrypt_aux_mnt*/volume | head -1); [ -f "$V" ]; }
undec() { sync; veracrypt -t --non-interactive -d $1 >/dev/null 2>&1 || { sleep 2; veracrypt -t --non-interactive -f -d $1; }; }
