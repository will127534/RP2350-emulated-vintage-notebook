#!/bin/bash
# run.sh <disk image> <commands ...>: pcfm on a copy of the image, port 7131 (PORT=), 4 instructions a microsecond (MIPS=), the commands of pcbench; BIN=./pcfm0 without the card
cd "$(dirname "$0")"; p=${PORT:-7131}; cp --sparse=always "$1" run$p.img; chmod u+w run$p.img; shift
VNB_PGM=$PGM nohup nice ${BIN:-./pcfm} -p $p -m 8 -fpu -mips ${MIPS:-4} -vga ../../vgabios.bin -hda run$p.img -c $OPT > run$p.log 2>&1 < /dev/null & pid=$!
sleep 0.5; python3 ../xc.py $p "$@"; kill $pid; [ -n "$KEEPIMG" ] || rm run$p.img
