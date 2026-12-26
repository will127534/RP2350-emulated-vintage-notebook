#!/bin/sh
# mkimg.sh <installed image>: img/plain.img = that, img/win.img = with ../../windrv/apm.py, img/power.img = and with POWER.EXE
cd "$(dirname "$0")"; mkdir -p img; export WIN31_ISO=${WIN31_ISO:-../../img/win31.iso}
cp "$1" img/plain.img && chmod u+w img/plain.img && python3 ../../windrv/apm.py img/plain.img img/win.img && python3 ../../windrv/apm.py img/plain.img img/power.img power
