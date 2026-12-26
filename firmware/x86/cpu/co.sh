#!/bin/sh
# co.sh [-n] <end> [cosim.py options] : build ../vnb386.c in our copy of the comparison harness (co/) and compare; -n: no build
cd "$(dirname "$0")"; [ -d co ] || { cp -r ../cosim co; sed -i 's#= \.\./#= ../../#' co/*.ini; }; cd co
if [ "$1" = -n ]; then shift; else TINY386=${TINY386:-../../tiny386} INCLUDE=.. ./build.sh ../vnb386.c > /dev/null || exit 2; fi
exec python3 cosim.py "$@"
