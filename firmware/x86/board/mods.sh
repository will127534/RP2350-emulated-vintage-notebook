#!/bin/bash
# mods.sh <recording 0|1 ...> -- <module names...> : load each RAM module through the probe and time it on instructions 60-100 million
cd "$(dirname "$0")"; recs=""; while [ "$1" != -- ]; do recs="$recs $1"; shift; done; shift
for r in $recs; do for m in "$@"; do python3 run.py wait 90 | tail -1; python3 run.py load $m.bin | tail -1; python3 run.py job mod=ram rec=$r from=${FROM:-6} to=${TO:-10}; done; done
python3 run.py wait 90; echo MODS DONE
