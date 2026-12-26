#!/bin/sh
# build.sh : the test programs (tiny386 at ../../tiny386)
cd "$(dirname "$0")" || exit 1
T=../../tiny386; O="-O2 -g -fno-strict-aliasing"; W="-std=c99 -Wall -Wextra -Wno-sign-compare"
gcc $O $W -DVNBVGA_TURN=0 -c ../vnbvga.c -o vnbvga.o && gcc $O $W -DVNBVGA_TURN=0 -c ../vnbrender.c -o vnbrender.o || exit 1
gcc $O -w -I$T -c refglue.c -o refglue.o || exit 1
gcc $O -w -I$T -D_GNU_SOURCE -o replay replay.c refglue.o $T/vgafont.c vnbvga.o vnbrender.o || exit 1
gcc $O -w -o frompic frompic.c vnbvga.o vnbrender.o || exit 1
gcc $O -w -I$T -D_GNU_SOURCE -o cost cost.c vnbvga.o vnbrender.o || exit 1
[ -f fuzz.c ] && { gcc $O -w -I$T -D_GNU_SOURCE -o fuzz fuzz.c refglue.o $T/vgafont.c vnbvga.o vnbrender.o || exit 1; }
[ -f bench.c ] && { gcc $O -w -I$T -D_GNU_SOURCE -o bench bench.c refglue.o $T/vgafont.c vnbvga.o vnbrender.o || exit 1; }
[ refrec -nt refrec.c ] && [ refrec -nt refglue.c ] || gcc -O2 -w -I$T -DI386_ENABLE_FPU -DREC -o refrec refrec.c refglue.c $T/i386.c $T/fpu.c $T/ini.c $T/i8259.c $T/i8254.c \
  $T/ide.c $T/vgafont.c $T/i8042.c $T/misc.c $T/adlib.c $T/ne2000.c $T/i8257.c $T/sb16.c $T/pcspk.c $T/pc.c $T/pci.c -lm
[ refown -nt ownglue.c ] && [ refown -nt vnbvga.o ] && [ refown -nt refrec.c ] || gcc -O2 -w -I$T -DI386_ENABLE_FPU -o refown refrec.c ownglue.c vnbvga.o vnbrender.o $T/i386.c $T/fpu.c $T/ini.c $T/i8259.c $T/i8254.c \
  $T/ide.c $T/vgafont.c $T/i8042.c $T/misc.c $T/adlib.c $T/ne2000.c $T/i8257.c $T/sb16.c $T/pcspk.c $T/pc.c $T/pci.c -lm || exit 1
mkdir -p own
echo built
