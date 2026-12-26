#!/bin/sh
# getpics.sh <dir on the Pi under test/> <dir here> [pattern] : fetch pictures as PNG
S="-o BatchMode=yes"; P=${PI:-pi@raspberrypi.local}; mkdir -p "$2"
ssh $S $P "cd ~/vnb/x86/vga/test/$1 && tar czf - $3" | tar xzf - -C "$2" --force-local 2>/dev/null
python - "$2" <<'X'
import sys,glob,os
from PIL import Image
for f in glob.glob(sys.argv[1]+"/*.p[pg]m"):
    im=Image.open(f); im=im.convert("1") if f.endswith("pgm") else im
    im.save(f[:-4]+".png"); os.remove(f)
X
