#!/bin/sh
# slow.sh <million instructions a second> : boot and Windows start at a held pace
cd "$(dirname "$0")"; export REF_MIPS=$1
for m in /S /3; do cp hd_win31.img fig.img; sed 's/hd_dos/fig/' hd_dos.ini > fig.ini; ./run.sh fig.ini; echo "== $1 M/s, WIN $m"
 ./rx.py "seen Booting from Hard" "seen C:\\>" "wait 500" "ftype WIN $m" stat "ftype \\n" "settle 16000 60000" "wait 100" stat; done; ./stop.sh; rm -f fig.i*
