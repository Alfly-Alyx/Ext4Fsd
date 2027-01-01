#!/bin/bash
# run.sh NAME : prepares the Windows disk and the test disks, then starts run.py
W=/mnt/w; rm -rf $W; mkdir -p $W out m; cp pkg/*.map pkg/*.pdb sys 2>/dev/null; cp --sparse=always /mnt/base.raw $W/win.raw || exit 1
bash $TOP/windows/inject.sh $W/win.raw guest/* sys/* || exit 1
free -g; nproc; df -h /mnt; lsblk -o NAME,SIZE,ROTA,MODEL
python3 -u run.py $1
