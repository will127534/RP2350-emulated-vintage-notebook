#!/bin/sh
# build.sh (T = tiny386): pcsetup = the whole PC as ../../../../pc/opltest builds it, with the firmware's own link and
# set-up device (../../wifi_link.c, net.c, setup.c) on a second thread, for fakeesp.py. SETUPAPP=0: pcsetup0, without the device
cd "$(dirname "$0")"; X=../../../..; X=$(cd ../../../.. && pwd); P=$X/pc; T=${T:-$X/tiny386}; V=$X/vga; I=$X/include; A=${SETUPAPP:-1}; o=o$A; mkdir -p $o/hardware $o/pico
for h in pico/stdlib hardware/gpio hardware/irq hardware/sync hardware/uart; do echo '#include "pico_shim.h"' > $o/$h.h; done; echo > $o/hw.h
sed 's/^#define W 720/#define W 800/;s/^#define H 480/#define H 600/' $P/pcbench.c > $o/pcbench.c
for f in machine kbc bios uart snd adlib opl2; do gcc -O2 -std=gnu99 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -Wno-sign-compare -DPC_PORTSTAT -DPC_SOUND=1 -DPC_ADLIB=1 -DPC_COM1 -DPC_SETUP=$A -I$P -I$I -c -o $o/$f.o $P/$f.c || exit 1; done
gcc -O2 -std=gnu99 -w -DPC_PORTSTAT -DPC_SOUND=1 -DPC_ADLIB=1 -DPC_COM1 -I$P -I$I -c -o $o/pcbench.o $o/pcbench.c || exit 1
N="wifi_link net"; [ $A = 1 ] && N="$N setup"; [ $A = 1 ] && L=-DWIFI_LINK_NETS=40
for f in $N; do printf '#include "pico_shim.h"\n#include <stddef.h>\nextern "C" {\n#include "%s"\n}\n' $X/board/net/$f.c > $o/$f.cpp
 g++ -O2 -g $S -w -fpermissive -DVINTAGE_NOTEBOOK_RP2350B -DSETUPAPP=$A $L -I$o -I. -I$X/board/net -I$X/board/panel -I$P -c -o $o/$f.o $o/$f.cpp || exit 1; done
g++ -O2 -Wall -I. -c -o $o/hostlink.o hostlink.cpp || exit 1
gcc -O2 -std=c99 -D_GNU_SOURCE -w -DAS_VIDEO_REF -fno-strict-aliasing -I$P -I$V -c -o $o/video_vnb.o $V/video_vnb.c || exit 1
for f in vnbvga vnbrender; do gcc -O2 -std=c99 -w -fno-strict-aliasing -c -o $o/$f.o $V/$f.c || exit 1; done
gcc -O2 -w -I$T -c -o $o/vgafont.o $T/vgafont.c || exit 1
[ $o/cpu.o -nt $X/cpu/vnb386.c ] || gcc -O2 -w -I$I -DVNB386_FPU=1 -c -o $o/cpu.o $X/cpu/vnb386.c || exit 1
n=pcsetup; [ $A = 0 ] && n=pcsetup0
g++ $S -o $n $o/*.o -lpthread && echo $n built
