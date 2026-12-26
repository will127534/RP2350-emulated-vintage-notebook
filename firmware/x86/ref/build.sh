#!/bin/sh
# build.sh : refbench2, the reference PC (tiny386 in ../tiny386) behind a socket, on a Linux computer
cd "$(dirname "$0")"; T=../tiny386
gcc -O2 -w -I$T -DI386_ENABLE_FPU -o refbench2 refbench2.c $T/i386.c $T/fpu.c $T/ini.c $T/i8259.c $T/i8254.c $T/ide.c $T/vga.c $T/vgafont.c \
  $T/i8042.c $T/misc.c $T/adlib.c $T/ne2000.c $T/i8257.c $T/sb16.c $T/pcspk.c $T/pc.c $T/pci.c -lm
