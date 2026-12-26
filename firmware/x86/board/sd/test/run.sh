#!/bin/bash
# run.sh (in a folder with hosttest built, see hosttest.c): grow.py's disk, then hosttest on FAT32 and exFAT cards, with only holes free and with room at the end; log t.log
I=../../../board/img
python3 grow.py $I/hd.img want.img ~/vnb/x86/pc 16 > /dev/null
gcc -O2 -g -w -DPCDISK_HOST_MKFS=1 -DFF_FS_NORTC=1 -I.. -o hosttest hosttest.c ../pcdisk.c ../ff.c ../ffunicode.c || exit 1
setsid nohup sh -c "stdbuf -oL ./hosttest fat32 $I/hd.map $I/hd.dat; stdbuf -oL ./hosttest exfat $I/hd.map $I/hd.dat 7; stdbuf -oL ./hosttest fat32 $I/hd.map $I/hd.dat 3 roomy; stdbuf -oL ./hosttest exfat $I/hd.map $I/hd.dat 4 roomy; echo ALLDONE" > t.log 2>&1 < /dev/null &
