#!/bin/bash
# [CASE='0 6000 1 0'] panelsim.sh <states' folder>: builds and runs panelsim.c in all its cases; pictures of the glass in ps/<case>/
cd "$(dirname "$0")"; mkdir -p mock/hardware/structs mock/pico ps
for h in hardware/{clocks,gpio,structs/sio,sync,pio,dma} pico/{time,stdlib} pico lcd_ls060.pio; do echo '#include "mock.h"' > mock/$h.h; done
gcc -O2 -w -fno-strict-aliasing -std=gnu11 -DGREY=1 -DVNB_GREY -DDISP_WIDTH=800 -DDISP_HEIGHT=600 -DPICO_UMAC_SYS_CLOCK_KHZ=300000 -DPICO_UMAC_LCD_PIO_TARGET_HZ=15000000 -I. -Imock -I.. -I../../../vga \
  -o panelsim panelsim.c ../../../vga/vnbvga.c ../../../vga/vnbrender.c || exit 1
r=0; S=$1; set -- "0 6000 1 0" "9000 6000 1 0" "4500 12000 1 0" "0 6000 0 0" "9000 6000 0 0" "0 6000 1 1"; [ -n "$CASE" ] && set -- "$CASE"
for k in "$@"; do
  d=ps/${k// /_}; mkdir -p $d; echo "== copy begins at, making takes, fast, keep: $k"
  ./panelsim $k $d $S/text.vga $S/{d_e1,d_e3,d_e4,b_2,w_vga}.vga || r=1
done; exit $r
