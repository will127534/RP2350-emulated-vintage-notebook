#!/bin/bash
# p2.sh <flash|ram|hot> <option ...> : both Windows starts with these pc.py options; the pid is in p.pid
cd "$(dirname "$0")"; echo $$ > p.pid; W=$1; shift; P="python3 pc.py $W"
for m in s 3; do echo "== $W win /$m $*"; $P go run=14000 $* "C:\\>|win /$m\\n"; sleep 14; $P wait 60; $P log | grep -E "seen|typed|last change 1|mode 6a"; done
echo ALLDONE
