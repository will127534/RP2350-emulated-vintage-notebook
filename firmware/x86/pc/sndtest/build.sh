#!/bin/sh
# build.sh (T = tiny386) : pcsnd1 (SOUND=0: pcsnd0) = the whole PC with our CPU, our VGA and
# sound and COM1, driven over a socket like pcbench. SOUND=0: without sound, to compare.
cd "$(dirname "$0")"; P=..; T=${T:-../../tiny386}; CPU=${CPU:-../../cpu/vnb386.c}; V=../../vga; o=o${SOUND:-1}; mkdir -p $o
S="machine kbc bios pcbench uart com_sock"; [ "${SOUND:-1}" = 1 ] && S="$S snd"
for f in $S; do gcc -O2 -std=gnu99 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -DPC_PORTSTAT -DPC_SOUND=${SOUND:-1} -DPC_COM1 -I$P -I$T -c -o $o/$f.o $P/$f.c || exit 1; done
gcc -O2 -std=c99 -D_GNU_SOURCE -DAS_VIDEO_REF -fno-strict-aliasing -I$P -I$V -c -o $o/video_vnb.o $V/video_vnb.c || exit 1
for f in vnbvga vnbrender; do gcc -O2 -std=c99 -fno-strict-aliasing -c -o $o/$f.o $V/$f.c || exit 1; done
gcc -O2 -w -I$T -c -o $o/vgafont.o $T/vgafont.c || exit 1
[ $o/cpu.o -nt $CPU ] || gcc -O2 -w -I$T -c -o $o/cpu.o $CPU || exit 1
gcc -o pcsnd${SOUND:-1} $o/*.o && ls -la pcsnd${SOUND:-1}
