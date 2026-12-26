#!/bin/sh
# getshots.sh <name>... : fetch ~/vnb/x86/ref/shots/<name>.ppm as shots/<name>.png
cd "$(dirname "$0")"; for n; do ./sh.sh -p shots/$n.ppm $n; done
