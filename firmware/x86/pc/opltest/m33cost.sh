#!/bin/sh
# m33cost.sh [compiler flags, e.g. -DADLIB_X2=0] : m33cost.c as Cortex-M33 code, run and counted on the Pi (as ../../cpu/m33.sh). TR = traces there
cd "$(dirname "$0")"; G="${ARM_GCC_BIN:-/c/Program Files (x86)/GNU Arm Embedded Toolchain/10 2021.10/bin}/arm-none-eabi-gcc"
T=$(mktemp -d); O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; D=vnb/x86/adlib
"$G" -mcpu=cortex-m33 -mthumb -mfloat-abi=soft ${OPT:--O2} -g -w -DBARE -DNDEBUG -DPC_SOUND=1 -DPC_ADLIB=1 -I.. -I../../include "$@" -nostartfiles -static -Wl,-Ttext=0x100000,-z,max-page-size=65536,-e,_start \
  -o "$T/m33cost" m33cost.c || exit 1
cp "$T/m33cost" "${KEEP:-/dev/null}" 2>/dev/null; scp -q $O "$T/m33cost" $H:$D/; rm -r "$T"
ssh $O $H "cd $D; chmod +x m33cost; ./m33cost $TR"
