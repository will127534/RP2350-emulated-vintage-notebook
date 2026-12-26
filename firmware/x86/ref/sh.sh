#!/bin/sh
# sh.sh <command...> : run a command on the Pi in ~/vnb/x86/ref     sh.sh -p <remote.ppm> <name> : fetch a screen as shots/<name>.png
O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; D=$(cd "$(dirname "$0")" && pwd -W 2>/dev/null || pwd)
exec 3<&0 </dev/null
if [ "$1" = -p ]; then mkdir -p "$D/shots"; ssh $O $H "cat vnb/x86/ref/$2" | python -c "import sys,io; from PIL import Image; Image.open(io.BytesIO(sys.stdin.buffer.read())).save(sys.argv[1])" "$D/shots/$3.png"
else ssh $O $H "cd vnb/x86/ref && $*"; fi
