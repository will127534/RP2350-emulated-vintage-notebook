#!/bin/sh
# start.sh <ini> [log] : (re)start refrec (or, with OWN=1, refown: the same PC on our VGA) on port 7095, stopping only the one this script started before
cd "$(dirname "$0")"
[ -f rr.pid ] && [ "$(cat /proc/$(cat rr.pid)/comm 2>/dev/null)" != "" ] && ls -l /proc/$(cat rr.pid)/cwd | grep -q x86/vga/test && kill $(cat rr.pid) && sleep 0.3
P=refrec; [ -n "$OWN" ] && P=refown
nohup ./$P $1 7095 $2 >rr.log 2>&1 & echo $! > rr.pid; sleep 1.5
