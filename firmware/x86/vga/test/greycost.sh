#!/bin/sh
# greycost.sh : greycost.c as Cortex-M33 code, counted on the Pi (as ../../pc/opltest/m33cost.sh). D = folder there, S = states in it
cd "$(dirname "$0")"; G="${ARM_GCC_BIN:-/c/Program Files (x86)/GNU Arm Embedded Toolchain/10 2021.10/bin}/arm-none-eabi-gcc"
T=$(mktemp -d); O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; D=${D:-vnb/x86/look}
"$G" -mcpu=cortex-m33 -mthumb -mfloat-abi=soft -O2 -g -w -DVNB_GREY -DNDEBUG -nostartfiles -static -Wl,-Ttext=0x100000,-z,max-page-size=65536,-e,_start -o "$T/greycost" greycost.c || exit 1
scp -q $O "$T/greycost" $H:$D/; rm -r "$T"
ssh $O $H "cd $D; chmod +x greycost; ./greycost ${S:-out/d_e1.vga out/d_t1.vga out/b_2.vga out/p_2.vga out/w_vga.vga out/w_svga.vga}"
