#!/bin/sh
# m33asm.sh [core flags] : as m33.sh, for the core built by cc_core.sh (so with fast.S when -DVNB386_ASM=1 is given).
# NAME= names the program on the Pi (default replay_asm); R= recordings; N= first instruction counted.
cd "$(dirname "$0")"; G="${ARM_GCC_BIN:-/c/Program Files (x86)/GNU Arm Embedded Toolchain/10 2021.10/bin}/arm-none-eabi-gcc"
T=$(mktemp -d); O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; P=${NAME:-replay_asm}
sh ./cc_core.sh "$T/core.o" -DBARE "$@" || exit 1
"$G" -mcpu=cortex-m33 -mthumb -mfloat-abi=soft -O2 -g -w -DBARE -DNDEBUG -I. -I../include "$@" -nostartfiles -static \
  -Wl,-Ttext=0x100000,-z,max-page-size=65536,-e,_start -o "$T/$P" replay.c "$T/core.o" || exit 1
cp "$T/$P" "${KEEP:-/dev/null}" 2>/dev/null
ssh $O $H "mkdir -p vnb/x86/asm; ln -sfn ../cpu/rec vnb/x86/asm/rec" && scp -q $O "$T/$P" $H:vnb/x86/asm/ || exit 1; rm -r "$T"
[ -n "$NORUN" ] && exit 0
ssh $O $H "cd vnb/x86/asm; chmod +x $P; for r in ${R:-enh std}; do timeout ${TMO:-80} ./$P rec/\$r.rec ${N:-60000000}; echo \"rc \$?\"; done"
