#!/bin/bash
# mkbig.sh out.raw : sparse 18 TiB ext4 volume in a GPT partition at 1 MiB
set -e
python3 - $1 <<'P'
import struct,uuid,zlib,os,sys
M=1<<20;n=18<<40;tot=n+2*M
out=os.open(sys.argv[1],os.O_RDWR|os.O_CREAT|os.O_TRUNC);os.ftruncate(out,tot)
L=tot//512;last=2048+n//512-1
ent=struct.pack('<16s16sQQQ72s',uuid.UUID('EBD0A0A2-B9E5-4433-87C0-68B6B72699C7').bytes_le,uuid.uuid4().bytes_le,2048,last,0,'E4BIG'.encode('utf-16le')).ljust(128*128,b'\0')
gu=uuid.uuid4().bytes_le
def hdr(me,alt,e):
    h=struct.pack('<8sIIIIQQQQ16sQIII',b'EFI PART',0x10000,92,0,0,me,alt,34,L-34,gu,e,128,128,zlib.crc32(ent))
    return (h[:16]+struct.pack('<I',zlib.crc32(h))+h[20:]).ljust(512,b'\0')
mbr=bytearray(512);mbr[446:462]=struct.pack('<B3sB3sII',0,b'\0\2\0',0xEE,b'\xff\xff\xff',1,0xffffffff);mbr[510:]=b'\x55\xaa'
for o,d in ((0,bytes(mbr)),(512,hdr(1,L-1,2)),(1024,ent),((L-33)*512,ent),((L-1)*512,hdr(L-1,1,L-33))):os.pwrite(out,d,o)
P
L=$(losetup -f --show -o 1048576 --sizelimit $((18<<40)) $1)
mkfs.ext4 -q -F -L E4BIG -N 9500000 -G 8192 -O ^has_journal,^metadata_csum_seed,^orphan_file -E lazy_itable_init=1,nodiscard $L
M=$(mktemp -d); mount $L $M; for i in $(seq 1 300); do mkdir $M/d$i; echo "contenu $i" > $M/d$i/f; done; umount $M
ds=$(debugfs -R "ls -l /" $L 2>/dev/null | awk '$2~/^4/ && $1>8445000{print "/"$NF}' | head -3)
./mkhigh $L $ds; e2fsck -fn $L; echo $ds | tr -d / > bigdirs.txt; losetup -d $L
