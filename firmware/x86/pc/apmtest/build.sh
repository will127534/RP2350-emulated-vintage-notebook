#!/bin/sh
# build.sh : on/pcdos and off/pcdos = the whole PC (our CPU with its FPU, our VGA at 800 x 600, sound, COM1), with and without -DPC_APM=1.
# T = tiny386 (its font only). lib.py drives them.
cd "$(dirname "$0")"; P=..; T=${T:-../../tiny386}; V=../../vga; I=../../include
mkdir -p pc; ln -sfn ../../comtest pc/comtest; ln -sf ../../vgabios.bin vgabios.bin	# where drive.py looks
for w in ${*:-on off}; do o=$w; mkdir -p $o; D=; [ $w = on ] && D=-DPC_APM=1
 sed 's/^#define W 720/#define W 800/;s/^#define H 480/#define H 600/' $P/pcbench.c > $o/pcbench.c
 for f in machine kbc bios pcbench uart com_sock snd; do s=$P/$f.c; [ $f = pcbench ] && s=$o/pcbench.c
  gcc -O2 -std=gnu99 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -DPC_PORTSTAT -DPC_SOUND=1 -DPC_COM1 $D -I$P -I$I -c -o $o/$f.o $s || exit 1; done
 { echo 'unsigned vnb_every = 16667;'; sed 's/< 16667/< vnb_every/' $V/video_vnb.c; } > $o/video_vnb.c	# for pcbench's command lat
 gcc -O2 -std=c99 -D_GNU_SOURCE -w -DAS_VIDEO_REF -fno-strict-aliasing -I$P -I$V -c -o $o/video_vnb.o $o/video_vnb.c || exit 1
 for f in vnbvga vnbrender; do gcc -O2 -std=c99 -w -fno-strict-aliasing -c -o $o/$f.o $V/$f.c || exit 1; done
 gcc -O2 -w -I$T -c -o $o/vgafont.o $T/vgafont.c || exit 1
 [ $o/cpu.o -nt ../../cpu/vnb386.c ] || gcc -O2 -w -I$I -DVNB386_FPU=1 -c -o $o/cpu.o ../../cpu/vnb386.c || exit 1
 gcc -o $o/pcdos $o/*.o && echo $o/pcdos built
done
