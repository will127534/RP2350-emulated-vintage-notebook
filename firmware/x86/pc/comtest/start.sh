#!/bin/sh
# start.sh [pcbench arguments]: fake modem on 7171 (modem.log) and pcbench_com on 7170 with a fresh copy of hd0.img; ends the two it started before.
# MODEM=pppmodem.py: the one with PPP behind it. IMG=<image>: that one, a copy; KEEP=1: itself, so that what the PC writes stays
cd "$(dirname "$0")"
for p in bench modem; do [ -f $p.pid ] && kill "$(cat $p.pid)" 2>/dev/null; done; sleep 0.3
IMG=${IMG:-hd0.img}; if [ -n "$KEEP" ]; then ln -sf "$IMG" hd.img; else rm -f hd.img; cp "$IMG" hd.img; fi
nohup python3 ${MODEM:-modem.py} 7171 modem.log > modem.out 2>&1 < /dev/null & echo $! > modem.pid
for i in 1 2 3 4 5 6 7 8 9; do sleep 0.3; grep -q ready modem.out && break; done
nohup ./${BIN:-pcbench_com} -p 7170 -vga ../../vgabios.bin -hda hd.img -com 7171 "$@" > bench.log 2>&1 < /dev/null & echo $! > bench.pid
sleep 1; kill -0 "$(cat bench.pid)" || cat bench.log
