#!/bin/sh
# run.sh <answers> [options of fputest] : builds our core and fputest on the Pi (~/vnb/x86/fpu/t) and compares with the answers of realfpu.exe
cd "$(dirname "$0")"; O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; D=vnb/x86/fpu/t; A=$1; shift
ssh $O $H "mkdir -p $D" && scp -q $O fpugen.h fputest.c accept.h ../../cpu/*.c ../../cpu/*.h ../../cpu/*.inc ../../include/i386.h $H:$D/ || exit 2
[ "$A" = - ] || scp -q $O "$A" $H:$D/ans || exit 2
ssh $O $H "cd $D && gcc -O1 -g -w -I. -DVNB386_FPU=1 -DVNB386_TRAP=1 $CF -o fputest fputest.c vnb386.c && timeout 95 ./fputest ans $* 2>/dev/null"
