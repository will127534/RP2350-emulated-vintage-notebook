#!/bin/sh
# run.sh <ini> : start refbench2 on port 7091 detached, its process id in run.pid (an old one is stopped first)
cd "$(dirname "$0")"; mkdir -p shots; ./stop.sh; nohup ./refbench2 "$1" ${2:-7091} > run.log 2>&1 < /dev/null & 
echo $! > "$(dirname "$0")/run.pid"; sleep 0.4
