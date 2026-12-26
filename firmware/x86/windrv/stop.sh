#!/bin/sh
# stop.sh : "quit" to the emulator that run.sh started, so that it writes out the disk image; by process id only if that fails
cd "$(dirname "$0")"; [ -f run.pid ] || exit 0; p=$(cat run.pid); timeout 5 ../ref/rx.py -p 7098 quit > /dev/null 2>&1
for i in 1 2 3 4 5 6 7 8 9 10; do kill -0 $p 2>/dev/null || break; sleep 0.1; done
kill -0 $p 2>/dev/null && { echo "stop.sh: killed, the image may be incomplete"; kill $p; }; rm -f run.pid
