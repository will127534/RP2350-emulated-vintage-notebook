#!/bin/sh
# m33.sh [extra compiler flags] : build replay as Cortex-M33 code (arm-none-eabi-gcc, as the firmware uses) that the
# Pi's 64-bit kernel can run as a 32-bit program, copy it to the Pi and run it on both recordings: host instructions per guest
# instruction of the very code that will run on the RP2350. (The cycle figure is the Pi's, not the M33's.)
cd "$(dirname "$0")"; G="${ARM_GCC_BIN:-/c/Program Files (x86)/GNU Arm Embedded Toolchain/10 2021.10/bin}/arm-none-eabi-gcc"
T=$(mktemp -d); O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}
"$G" -mcpu=cortex-m33 -mthumb -mfloat-abi=soft ${OPT:--O2} -g -w -DBARE -DNDEBUG -I. -I../include "$@" -nostartfiles -static -Wl,-Ttext=0x100000,-z,max-page-size=65536,-e,_start \
  -o "$T/replay_m33" replay.c vnb386.c || exit 1
cp "$T/replay_m33" "${KEEP:-/dev/null}" 2>/dev/null; scp -q $O "$T/replay_m33" $H:vnb/x86/cpu/; rm -r "$T"
ssh $O $H "cd vnb/x86/cpu; chmod +x replay_m33; for r in ${R:-enh std}; do timeout 80 ./replay_m33 rec/\$r.rec 60000000; done"
