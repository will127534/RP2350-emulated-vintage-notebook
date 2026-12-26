#!/bin/sh
# pics.sh <out.png> <ppm names in ~/vnb/x86/cpu/co ...> : fetch screens and put them below each other in one picture
o=$1; shift; D=$(mktemp -d); i=0; L=""
for f in "$@"; do i=$((i+1)); scp -q -o BatchMode=yes "${PI:-pi@raspberrypi.local}:vnb/x86/cpu/co/$f" "$D/$i.ppm" && L="$L $D/$i.ppm"; done
python -c "
import sys
from PIL import Image
a=[Image.open(f).convert('RGB') for f in sys.argv[2:]]
im=Image.new('RGB',(max(x.width for x in a),sum(x.height+4 for x in a)),'red'); y=0
for x in a: im.paste(x,(0,y)); y+=x.height+4
im.save(sys.argv[1])" "$o" $L; rm -r "$D"
