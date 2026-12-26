#!/bin/bash
# exit.sh <3|s> [image]: Windows left (its exit sound), and started a second time
cd "$(dirname "$0")"; m=$1; IMG=${2:-~/vnb/x86/sound/hd_sound.img}
./run.sh $IMG 'until 60 C:\>' "type win /$m\\n" 'wait 13000' 'wav w_exit.wav' 'down 38' 'key 3e' 'up 38' 'wait 900' 'key 1c' 'until 15 C:\>' 'wait 500' "type win /$m\\n" 'wait 13000' 'wav -' log | grep -v '> ok$'; python3 wavcheck.py w_exit.wav 200
