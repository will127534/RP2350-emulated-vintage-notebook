#!/bin/sh
# line.sh: COM1, one after the other: net.py without and with APM; then 16,384 bytes through COMT.COM (../comtest) in a DOS box of enhanced Windows. Log to stdout
cd "$(dirname "$0")"
for a in "off plain 7651" "on win 7652" "off plain 7651" "on win 7652"; do timeout 100 python3 net.py $a | grep -E "ready|right"; done
for w in off on; do python3 comt.py $w win 7680; done; echo LINEEND
