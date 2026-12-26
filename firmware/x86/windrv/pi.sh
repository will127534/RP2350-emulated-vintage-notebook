#!/bin/sh
# pi.sh push | pi.sh <command> | pi.sh -p <name> ... : copy the scripts to the Pi / run there in ~/vnb/x86/windrv / fetch shots/<name>.ppm as PNG
O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; D=$(cd "$(dirname "$0")" && pwd -W 2>/dev/null || pwd)
if [ "$1" = push ]; then scp -q $O "$D"/*.py "$D"/*.sh $H:vnb/x86/windrv/ && ssh $O $H "cd vnb/x86/windrv && chmod +x *.sh *.py"
elif [ "$1" = -p ]; then shift; for n; do ssh $O $H "cat vnb/x86/windrv/shots/$n.ppm" < /dev/null | python -c "import sys,io; from PIL import Image; i=Image.open(io.BytesIO(sys.stdin.buffer.read())).convert('RGB'); c=i.getcolors(99); two={x[1] for x in c}<={(0,0,0),(255,255,255)}; print(sys.argv[1],i.size,c if len(c)<5 else len(c)); (i.convert('1',dither=0) if two else i).save(sys.argv[1],optimize=True)" "$D/shots/$n.png"; done
elif [ "$1" = bg ]; then shift; ssh $O $H "cd vnb/x86/windrv; nohup sh -c \"$*\" > bg.log 2>&1 < /dev/null &" < /dev/null
else ssh $O $H "cd vnb/x86/windrv && $*" < /dev/null; fi
