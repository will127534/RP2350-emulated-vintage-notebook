#!/bin/sh
# buildpc.sh [CPU source file, default tiny386's] : x86/pc's pcbench with vnbvga, as vga/test/pcbench_vnb. Nothing is written in x86/pc.
cd "$(dirname "$0")"; P=../../pc; T=../../tiny386; CPU=${1:-$T/i386.c}; mkdir -p po
for f in machine kbc bios pcbench; do gcc -O2 -std=gnu99 -w -DPC_PORTSTAT -I$P -I$T -c -o po/$f.o $P/$f.c || exit 1; done
gcc -O2 -std=c99 -D_GNU_SOURCE -Wall -Wextra -DAS_VIDEO_REF -fno-strict-aliasing -I$P -I.. -c -o po/video_vnb.o ../video_vnb.c || exit 1
for f in vnbvga vnbrender; do gcc -O2 -std=c99 -Wall -fno-strict-aliasing -c -o po/$f.o ../$f.c || exit 1; done
gcc -O2 -w -I$T -c -o po/vgafont.o $T/vgafont.c || exit 1
c=po/cpu_$(echo "$CPU" | tr -c 'A-Za-z0-9\n' _).o; [ $c -nt $CPU ] || gcc -O2 -w -I$T $CPUFLAGS -c -o $c $CPU || exit 1
gcc -o ${OUT:-pcbench_vnb} po/machine.o po/kbc.o po/bios.o po/pcbench.o po/video_vnb.o po/vnbvga.o po/vnbrender.o po/vgafont.o $c && echo pcbench built
