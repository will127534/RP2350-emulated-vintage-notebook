#!/bin/sh
# run.sh <end> [options] : our CPU (build/new) against the reference (build/ref) up to <end> instructions or the first difference.
# Options are cosim.py's: -a / -b other programs, -i another ini, -e events, -c interval, -o output folder. See README.md.
cd "$(dirname "$0")"; exec python3 cosim.py "$@"
