#!/bin/bash
# win.sh <3|s> [image]: Windows starts; what it plays into w_win<mode>.wav, a picture beside it
cd "$(dirname "$0")"; m=$1; IMG=${2:-~/vnb/x86/sound/hd_sound.img}
./run.sh $IMG "until 60 C:\\>" "wav w_win$m.wav" "type win /$m\\n" "wait 14000" "shot w_win$m.ppm" "wav -" stat log; python3 wavcheck.py w_win$m.wav 200
