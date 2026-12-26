#!/bin/sh
# m33.sh <answers | -> [core flags] : fputest and fpucost as Cortex-M33 code, run on the Pi (32-bit mode). `-': the answers already there.
cd "$(dirname "$0")"; G="${ARM_GCC_BIN:-/c/Program Files (x86)/GNU Arm Embedded Toolchain/10 2021.10/bin}/arm-none-eabi-gcc"; C=../../cpu
O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; D=vnb/x86/fpu/t; A=$1; shift; T=$(mktemp -d)
sh $C/cc_core.sh $T/core.o -DBARE -DVNB386_FPU=1 "$@" || exit 1
for p in fputest fpucost; do
	"$G" -mcpu=cortex-m33 -mthumb -mfloat-abi=soft -O2 -g -w -DBARE -DNDEBUG -I. -I$C -I../../include -nostartfiles -static -Wl,-Ttext=0x100000,-z,max-page-size=65536,-e,_start -o $T/${p}_m33 $p.c $T/core.o || exit 1
done
scp -q $O $T/*_m33 $H:$D/ || exit 1; [ "$A" = - ] || scp -q $O "$A" $H:$D/ansm || exit 1; rm -r $T
ssh $O $H "cd $D; chmod +x *_m33; timeout 95 ./fputest_m33 ansm 2>/dev/null | grep -E '^ALL|vectors, [1-9]'; ./fpucost_m33"
