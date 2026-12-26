#!/bin/sh
# modes.sh: modes.c with our core and with tiny386's on the Pi; the difference (only the instruction pointers and opcode are expected)
cd "$(dirname "$0")"; O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; D=vnb/x86/fpu/t
scp -q $O modes.c ../../cpu/*.c ../../cpu/*.h ../../cpu/*.inc ../../include/i386.h $H:$D/ || exit 2
ssh $O $H "cd $D && gcc -O1 -w -I. -DVNB386_FPU=1 -o modes_own modes.c vnb386.c && { [ -f tiny.o ] || gcc -O1 -w -I../../tiny386 -DI386_ENABLE_FPU -c -o tiny.o ../../tiny386/i386.c; } &&
gcc -O1 -w -I../../tiny386 -DI386_ENABLE_FPU -o modes_tiny modes.c tiny.o ../../tiny386/fpu.c -lm; ./modes_own > o1; ./modes_tiny > o2; cat o1; echo; echo '< ours, > tiny386'; diff o1 o2"
