#!/bin/sh
# build.sh : pcdos = the whole PC (../pc) with our CPU and its FPU, our VGA (800 x 600), sound and COM1, driven over a socket like pcbench.
cd "$(dirname "$0")"; P=../pc; T=${T:-../tiny386}; V=../vga; I=../include; o=o; mkdir -p $o
sed 's/^#define W 720/#define W 800/;s/^#define H 480/#define H 600/' $P/pcbench.c > $o/pcbench.c
for f in machine kbc bios pcbench uart com_sock snd; do s=$P/$f.c; [ $f = pcbench ] && s=$o/pcbench.c
 gcc -O2 -std=gnu99 -w -DPC_PORTSTAT -DPC_SOUND=1 -DPC_COM1 -I$P -I$I -c -o $o/$f.o $s || exit 1; done
gcc -O2 -std=c99 -D_GNU_SOURCE -w -DAS_VIDEO_REF -fno-strict-aliasing -I$P -I$V -c -o $o/video_vnb.o $V/video_vnb.c || exit 1
for f in vnbvga vnbrender; do gcc -O2 -std=c99 -w -fno-strict-aliasing -c -o $o/$f.o $V/$f.c || exit 1; done
gcc -O2 -w -I$T -c -o $o/vgafont.o $T/vgafont.c || exit 1
[ $o/cpu.o -nt ../cpu/vnb386.c ] || gcc -O2 -w -I$I -DVNB386_FPU=1 -c -o $o/cpu.o ../cpu/vnb386.c || exit 1
gcc -o pcdos $o/*.o && echo pcdos built
