#!/bin/sh
# stop.sh : stop the refbench2 that run.sh started. By "quit", so that it writes out what it holds of the disk images: a
# killed emulator loses the last blocks (stdio buffers). The process id only if that does not help.
cd "$(dirname "$0")"; [ -f run.pid ] || exit 0; p=$(cat run.pid)
timeout 5 ./rx.py quit > /dev/null 2>&1
for i in 1 2 3 4 5 6 7 8 9 10; do kill -0 $p 2>/dev/null || break; sleep 0.1; done
kill -0 $p 2>/dev/null && { echo "stop.sh: killed, the image may be incomplete"; kill $p; }
rm -f run.pid
