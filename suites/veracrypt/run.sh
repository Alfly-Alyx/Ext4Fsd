#!/bin/bash
. $TOP/suites/vm.sh; export DEBIAN_FRONTEND=noninteractive; R=https://github.com/veracrypt/VeraCrypt/releases/download/VeraCrypt_1.26.24
curl -sSfL --retry 4 -o vc.deb $R/veracrypt-console-1.26.24-Ubuntu-24.04-amd64.deb && curl -sSfL --retry 4 -o VeraCrypt.msi $R/VeraCrypt_Setup_x64_1.26.24.msi || exit 1
apt-get install -y ./vc.deb cryptsetup-bin >/dev/null || exit 1
bash mkdisks.sh $W 2>&1 | grep -v "HOST.ntfs\|mkntfs\|To boot\|will not be" | sed 's/^/linux: /'; [ -f LUKS.sum ] || exit 1
echo "$1" > guest/mode.txt; FILES="$DRV/Ext2Fsd.sys $PK/test.cer $TOP/suites/driver.ps1 VeraCrypt.msi"; for f in uext.dll e2fsck.exe; do [ -f $SYS/$f ] && FILES="$FILES $SYS/$f" || FILES="$FILES $PK/all/$f"; done; [ -f $SYS/Ext2Defrag.exe ] && FILES="$FILES $SYS/Ext2Defrag.exe"
vm 75 HDD SSD SSD0 P2 P3 PBAD LOCK LUKS HOST UEXT UNTFS UHOST; r=$?
# 0.71 has neither the check nor the format programs
bash verify.sh $W "$1" || r=1; exit $r
