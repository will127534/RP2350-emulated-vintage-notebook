#!/bin/sh
# tour.sh <image> <prefix> [/S or /3] : the same tour of Windows on a copy of any image; pictures shots/<prefix>_*.ppm
cd "$(dirname "$0")"; p=shots/$2; ./stop.sh; cp $1 tour.img; sed "s/^hda.*/hda = tour.img/" ${1%.img}.ini > tour.ini; ./run.sh tour.ini
./rx.py "until C:" "wait 1000" "=WIN ${3:-/3}" "settle 2500 20000" vga "alt w" "type 1" "wait 500" "alt w" "type 2" "wait 500" "alt w" "type 3" "wait 500" "alt w" "type 4" "wait 500" "alt w" "type t" "wait 700" "shot ${p}_program_manager.ppm" \
 "run notepad" "type The quick brown fox jumps over the lazy dog.\n0123456789 ABCDEFGHIJKLMNOPQRSTUVWXYZ\n\nWindows 3.1 on a one-bit panel." "wait 300" "shot ${p}_notepad.ppm" "alt 3e" "wait 700" "shot ${p}_dialog.ppm" "type n" "wait 700" \
 "run winfile" "wait 1500" "shot ${p}_file_manager.ppm" "alt 3e" "wait 700" "run pbrush" "wait 2000" "shot ${p}_paintbrush.ppm" "alt 3e" "wait 700" \
 "run write readme.wri" "wait 2500" "shot ${p}_write.ppm" "alt 3e" "wait 700" \
 "run control" "wait 1000" "shot ${p}_control_panel.ppm" "alt 3e" "wait 700" "run control color" "wait 1500" "alt 50" "wait 700" "shot ${p}_color.ppm" "key 01" "wait 300" "key 01" "wait 1000" \
 "run command" "wait 3000" "=MEM" "wait 1000" "shot ${p}_dos_box.ppm" "alt 1c" "wait 2500" "shot ${p}_dos_box_window.ppm" "alt 1c" "wait 1500" "=EXIT" "wait 1500"
