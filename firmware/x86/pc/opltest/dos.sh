#!/bin/bash
# dos.sh [image]: FMSCALE.COM at the DOS prompt, through 388h and through the Sound Blaster's 228h; WAV files, and what the screen says
cd "$(dirname "$0")"; python3 mkfm.py .; cp --sparse=always ${1:-../../../card_fm.img} fm$$.img; chmod u+w fm$$.img
python3 ../../ref/fat16.py put fm$$.img "" FMSCALE.COM
FM_TRACE=dos.fm ./run.sh fm$$.img 'until 60 C:\>' 'wav w_fm388.wav' 'type c:\fmscale\n' 'wait 4500' 'wav w_fm228.wav' 'type c:\fmscale 2\n' 'wait 4500' 'wav -' text | grep -v '> ok$'
rm fm$$.img
for f in w_fm388 w_fm228; do python3 ../sndtest/wavcheck.py $f.wav 30 600; done
