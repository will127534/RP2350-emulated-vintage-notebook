#!/bin/sh
# vbetest.sh : what the vgabios makes of our VBE answer, and of none at all (NOVBE=1)
cd "$(dirname "$0")"; export OWN=1
sh start.sh boot.ini; echo "with our answer:"
python3 ../../pc/xc.py 7095 "wait 500" "int10 6a 0 0 0" "int10 f00 0 0 0" "int10 3 0 0 0" "int10 4f02 102 0 0" "int10 4f03 0 0 0" "int10 3 0 0 0" "int10 4f02 101 0 0" "int10 4f03 0 0 0" "int10 4f02 111 0 0" "int10 4f03 0 0 0"
export NOVBE=1; sh start.sh boot.ini; echo "with none:"
python3 ../../pc/xc.py 7095 "wait 500" "int10 f00 0 0 0" "int10 12 0 0 0" "int10 f00 0 0 0" "int10 6a 0 0 0" "int10 f00 0 0 0"
