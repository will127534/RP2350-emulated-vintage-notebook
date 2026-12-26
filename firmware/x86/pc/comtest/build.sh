#!/bin/sh
# build.sh : pcbench_com = our machine with COM1 (PC_COM1), our CPU, our VGA (800 x 600, pictures as shown on the panel).
# NOCOM=1: the same without the port. Needs ../../tiny386 (font only) and ../../vgabios.bin.
cd "$(dirname "$0")"; T=../../tiny386; I=../../include; V=../../vga; o=o${NOCOM:+n}; D=${NOCOM:+-DNOCOM}; D=${D:--DPC_COM1}; mkdir -p $o
W="-Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter"; F="machine kbc bios pcbench"; [ -n "$NOCOM" ] || F="$F uart com_sock"
sed 's/^#define W 720/#define W 800/;s/^#define H 480/#define H 600/' ../pcbench.c > $o/pcbench.c
for f in $F; do s=../$f.c; [ $f = pcbench ] && s=$o/pcbench.c; gcc -O2 -std=gnu99 $W -DPC_PORTSTAT $D -I.. -I$I -c -o $o/$f.o $s || exit 1; done
gcc -O2 -std=c99 -D_GNU_SOURCE -w -DAS_VIDEO_REF -fno-strict-aliasing -I.. -I$V -c -o $o/video_vnb.o $V/video_vnb.c || exit 1
for f in vnbvga vnbrender; do gcc -O2 -std=c99 -w -fno-strict-aliasing -c -o $o/$f.o $V/$f.c || exit 1; done
gcc -O2 -w -I$T -c -o $o/vgafont.o $T/vgafont.c || exit 1
c=$o/cpu.o; [ $c -nt ../../cpu/vnb386.c ] || gcc -O2 -w -I$I -c -o $c ../../cpu/vnb386.c || exit 1
gcc -o ${OUT:-pcbench_com${NOCOM:+_off}} $o/*.o && echo built
