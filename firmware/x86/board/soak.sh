#!/bin/bash
# soak.sh <n>: n starts of Windows with fast=1; does the chip restart, is the picture the same
for k in $(seq $1); do for w in 3 s; do
 python3 pc.py ram go fast=1 run=7000 "C:\\>|win /$w\\n"; sleep 1; python3 pc.py ram wait 40 | grep -E "^run|chip"
 python3 pc.py ram shot q.pbm; md5sum < q.pbm; done; done; echo SOAKDONE
