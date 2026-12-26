#!/bin/bash
# run.sh <disk image> <commands ...>: pcsnd on a copy of the image, port 7096 (PORT=), the commands of pcbench; BIN=./pcsnd0 without sound
cd "$(dirname "$0")"; p=${PORT:-7096}; cp --sparse=always "$1" run$p.img; shift
nohup ${BIN:-./pcsnd1} -p $p -m 8 -vga ../../vgabios.bin -hda run$p.img -c $OPT > run$p.log 2>&1 < /dev/null & pid=$!
sleep 0.5; python3 ../xc.py $p "$@"; kill $pid; rm run$p.img
