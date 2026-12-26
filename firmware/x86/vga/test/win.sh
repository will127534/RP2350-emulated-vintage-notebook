#!/bin/sh
# win.sh <mono|vga|svga> : boot a scratch copy of ../win/<name>.img in refrec, recording win_<name>.vlog from power-on (OWN=1 win.sh ...: on our VGA)
cd "$(dirname "$0")"; cp ../win/$1.img run_$1.img
sed "s/fda = boot.img/hda = run_$1.img/" boot.ini > win_$1.ini
sh start.sh win_$1.ini win_$1.vlog
python3 ../../pc/xc.py 7095 "wait 8000" "frame dos" "type win\n" "wait 3000" "frame logo" "wait 12000" "frame progman"
