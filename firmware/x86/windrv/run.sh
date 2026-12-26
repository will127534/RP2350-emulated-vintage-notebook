#!/bin/sh
# run.sh <ini> [program] : start the emulator on port 7098, detached; process id in run.pid. An old one is stopped first
cd "$(dirname "$0")"; mkdir -p shots; ./stop.sh; nohup ${2:-../ref/refbench2} "$1" 7098 > run.log 2>&1 < /dev/null &
echo $! > "$(dirname "$0")/run.pid"; sleep 0.5
