#!/bin/sh
# build macbench on the Pi (run in ~/vnb/bench after unpacking the umac sources into umac/ and copying
# pico-mac src/menubar_battery.c and include/menubar_battery.h here)
cd "$(dirname "$0")"; U=umac; M=$U/external/Musashi
gcc -O2 -w -DSIM -DPROFILE_INSTR_HOOK=1 -DM68K_PACKED_DISPATCH=1 -DUMAC_FAST=2 -DUMAC_MEMSIZE=4096 -DDISP_WIDTH=800 -DDISP_HEIGHT=600 -DMUSASHI_CNF=\"../include/m68kconf.h\" -I$U/include -I$M -I. -o macbench macbench.c menubar_battery.c \
  $(ls $U/src/*.c | grep -v unix_main) $M/m68kcpu.c $M/m68kdasm.c $M/m68kops_packed.c $M/softfloat/softfloat.c -lm
