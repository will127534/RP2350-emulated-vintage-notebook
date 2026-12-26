#!/bin/sh
# big.sh <folder for the answers> <vectors per group> <seed> ... : several runs; prints the totals of each and what is not accepted
cd "$(dirname "$0")"; T=$1; N=$2; shift 2
for s in "$@"; do ./build/realfpu.exe $T/big.ans $N $s > /dev/null && sh run.sh $T/big.ans -k 3 > $T/big_$s.txt; echo "seed $s: $(tail -1 $T/big_$s.txt)"; done; rm -f $T/big.ans
