#!/bin/sh
# start.sh <pcbench arguments> : runs pcbench ($BIN, default ./pcbench) in the background, pid in run.pid, output in run.log;
# stops the last one first
cd "$(dirname "$0")"
[ -f run.pid ] && kill "$(cat run.pid)" 2>/dev/null && sleep 0.3
nohup ${BIN:-./pcbench} "$@" > run.log 2>&1 < /dev/null &
echo $! > run.pid; sleep 0.4; kill -0 "$(cat run.pid)" 2>/dev/null || { echo "did not start:"; cat run.log; }
