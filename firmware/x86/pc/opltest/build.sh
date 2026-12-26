#!/bin/sh
# build.sh (T = tiny386) : pcfm = the whole PC with our CPU and its FPU, our VGA (800 x 600), sound, COM1 and the AdLib card, driven
# like pcbench; ADLIB=0: pcfm0, without the card. oplt = the chip alone (oplt.c).
cd "$(dirname "$0")"; P=..; T=${T:-../../tiny386}; V=../../vga; I=../../include; A=${ADLIB:-1}; o=o$A; mkdir -p $o
sed 's/^#define W 720/#define W 800/;s/^#define H 480/#define H 600/' $P/pcbench.c > $o/pcbench.c
S="machine kbc bios uart com_sock snd"; [ $A = 1 ] && S="$S adlib opl2"
for f in $S; do gcc -O2 -std=gnu99 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -Wno-sign-compare -DPC_PORTSTAT -DPC_SOUND=1 -DPC_ADLIB=$A -DPC_COM1 $D -I$P -I$I -c -o $o/$f.o $P/$f.c || exit 1; done
gcc -O2 -std=gnu99 -w -DPC_PORTSTAT -DPC_SOUND=1 -DPC_ADLIB=$A -DPC_COM1 -I$P -I$I -c -o $o/pcbench.o $o/pcbench.c || exit 1
gcc -O2 -std=c99 -D_GNU_SOURCE -w -DAS_VIDEO_REF -fno-strict-aliasing -I$P -I$V -c -o $o/video_vnb.o $V/video_vnb.c || exit 1
for f in vnbvga vnbrender; do gcc -O2 -std=c99 -w -fno-strict-aliasing -c -o $o/$f.o $V/$f.c || exit 1; done
gcc -O2 -w -I$T -c -o $o/vgafont.o $T/vgafont.c || exit 1
[ $o/cpu.o -nt ../../cpu/vnb386.c ] || gcc -O2 -w -I$I -DVNB386_FPU=1 -c -o $o/cpu.o ../../cpu/vnb386.c || exit 1
n=pcfm; [ $A = 0 ] && n=pcfm0
gcc -o $n $o/*.o && echo $n built
[ $A = 0 ] || gcc -O2 -std=gnu99 -Wall -o oplt oplt.c -I$P -I$I -lm && echo oplt built
