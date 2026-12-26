#!/bin/sh
# ref.sh <hda image> [fda] : the reference PC (../ref/refbench2: tiny386 + SeaBIOS) on our port, for comparison
cd "$(dirname "$0")"; [ -f run.pid ] && kill "$(cat run.pid)" 2>/dev/null && sleep 0.3
{ echo "[pc]"; echo "bios = ../bios.bin"; echo "vga_bios = ../vgabios.bin"; echo "mem_size = 8M"; echo "vga_mem_size = 256K"
[ "$1" != - ] && echo "hda = $1"; [ -n "$2" ] && echo "fda = $2"
echo "fill_cmos = 1"; echo "[display]"; echo "width = 720"; echo "height = 480"; echo "[cpu]"; echo "gen = 3"; echo "fpu = 0"; } > ref.ini
[ -n "$MIPS" ] && export REF_MIPS=$MIPS
nohup ${REF:-../ref/refbench2} ref.ini 7094 > run.log 2>&1 < /dev/null &
echo $! > run.pid; sleep 0.5
