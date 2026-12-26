#!/bin/bash
# box.sh [image]: FMSCALE.COM in a full-screen DOS box of enhanced mode, twice, then CANYON.MID in Windows: VADLIBD hands the card over and back
cd "$(dirname "$0")"; python3 mkfm.py .; cp --sparse=always ${1:-../../../card_fm.img} bx$$.img; chmod u+w bx$$.img; python3 ../../ref/fat16.py put bx$$.img "" FMSCALE.COM
export PGM=w_box.pgm
./run.sh bx$$.img 'until 60 C:\>' 'type win /3\n' 'wait 14000' 'down 38' 'key 21' 'up 38' 'wait 600' 'type r' 'wait 1000' 'type command.com\n' 'wait 5000' 'wav w_box.wav' 'type c:\fmscale\n' 'wait 4500' 'type c:\fmscale 2\n' 'wait 4500' text 'type exit\n' 'wait 4000' \
  'down 38' 'key 21' 'up 38' 'wait 600' 'type r' 'wait 1000' 'type mplayer c:\windows\canyon.mid\n' 'wait 4000' 'key 39' 'wait 8000' 'shot w.ppm' 'wav -' | grep -v '> ok$'
rm bx$$.img; python3 ../sndtest/wavcheck.py w_box.wav 500 300
