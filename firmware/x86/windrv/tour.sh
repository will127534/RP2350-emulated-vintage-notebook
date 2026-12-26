#!/bin/sh
# tour.sh <ini> <prefix> </S or /3> : the test walk through Windows on a scratch copy of the image; pictures shots/<prefix>_*.ppm
# The *_a / *_b pairs must be the same picture (cmp at the end): the pointer went over everything in between; a window was dragged
# away and back; a DOS box took the screen and gave it back.
cd "$(dirname "$0")"; p=shots/$2; ./stop.sh; cp ${1%.ini}.img tour_$2.img; sed "s/^hda.*/hda = tour_$2.img/" $1 > tour_$2.ini; ./run.sh tour_$2.ini; R="../ref/rx.py -p 7098"
SWEEP='go 0 0;go 790 0;go 790 590;go 0 590;go 400 300;go 120 80;go 640 590;go 300 200'
sweep() { echo "$SWEEP" | tr ';' '\n' | while read l; do $R "$l"; done; }
$R "until C:" "wait 1000" "=WIN $3" "settle 2500 25000" vga "alt w" "type 1" "wait 500" "alt w" "type 2" "wait 500" "alt w" "type 3" "wait 500" "alt w" "type t" "wait 700" "go 300 200" "shot ${p}_program_manager.ppm"
cp ${p}_program_manager.ppm ${p}_pointer_a.ppm; sweep; $R "shot ${p}_pointer_b.ppm"
$R "alt f" "wait 300" "shot ${p}_menu.ppm" "key 01" "key 01" \
 "run notepad" "type The quick brown fox jumps over the lazy dog.\n0123456789 ABCDEFGHIJKLMNOPQRSTUVWXYZ\n\nWindows 3.1 at 800 x 600, one bit a dot." "wait 300" "shot ${p}_notepad.ppm" "alt 3e" "wait 700" "shot ${p}_dialog.ppm" "type n" "wait 700" \
 "run winfile" "wait 1500" "shot ${p}_file_manager.ppm" "alt 3e" "wait 700"
$R "run write readme.wri" "wait 2500" "shot ${p}_write.ppm" "key e051" "wait 700" "key e051" "wait 700" "key e049" "wait 700" "key e049" "wait 700" "shot ${p}_write_scrolled_back.ppm" "alt 3e" "wait 700" \
 "run control" "wait 1000" "shot ${p}_control_panel.ppm" "alt 3e" "wait 700"
$R "go 300 200" "shot ${p}_dosbox_a.ppm" "run command" "wait 3000" "=MEM" "wait 1000" "shot ${p}_dos_box.ppm" text "=EXIT" "wait 2500" "shot ${p}_dosbox_b.ppm" vga
[ "$3" = /3 ] && $R "run command" "wait 2500" "alt 1c" "wait 2500" "=DIR C:\\WINDOWS\\*.INI" "wait 1500" "shot ${p}_dos_box_window.ppm" "alt 1c" "wait 1500" "shot ${p}_dos_box_full_again.ppm" "=EXIT" "wait 2000" "shot ${p}_dosbox_c.ppm" vga
for q in pointer:b dosbox:b dosbox:c; do n=${q%:*}; b=${p}_${n}_${q#*:}.ppm; [ -f $b ] && { cmp -s ${p}_${n}_a.ppm $b && echo "SAME $b" || echo "DIFFERENT $b"; }; done
