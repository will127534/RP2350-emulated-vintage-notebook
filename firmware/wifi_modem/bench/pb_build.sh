#!/bin/sh
# build pbbench (PowerBook 100 test machine) on the Pi, in ~/vnb/pb with the umac sources in umac/
cd "$(dirname "$0")"; U=umac; M=$U/external/Musashi
gcc -O2 -w -DSIM -DUMAC_PB100=1 -DM68K_PACKED_DISPATCH=1 -DUMAC_FAST=2 -DUMAC_MEMSIZE=8192 -DPB_WIDTH=800 -DPB_HEIGHT=600 -DDISP_WIDTH=800 -DDISP_HEIGHT=600 -DMUSASHI_CNF=\"../include/m68kconf.h\" -I$U/include -I$M -I. -o pbbench pbbench.c \
  $U/src/pb100.c $U/src/via.c $U/src/scc.c $U/src/disc.c $M/m68kcpu.c $M/m68kdasm.c $M/m68kops_packed.c $M/softfloat/softfloat.c -lm
