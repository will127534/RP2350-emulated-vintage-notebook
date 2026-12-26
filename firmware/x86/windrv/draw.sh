#!/bin/sh
# draw.sh <ini> <prefix> </S or /3> : Paintbrush, dragging and sizing windows, DOS graphics in a box, leaving and starting again
cd "$(dirname "$0")"; p=shots/$2; ./stop.sh; cp ${1%.ini}.img draw_$2.img; sed "s/^hda.*/hda = draw_$2.img/" $1 > draw_$2.ini
python3 - <<P
import sys; sys.path.append("../ref"); import fat16
F=fat16.Fat("draw_$2.img")   # two DOS programs: mode 13h / 12h, fill the screen, wait for a key, back to text
F.put("","G13.COM",bytes.fromhex("b81300cd10b800a08ec031ff89f8aa81ff00fa75f731c0cd16b80300cd10cd20"))
F.put("","G12.COM",bytes.fromhex("b81200cd10b800a08ec031ffb90096b055f3aa31c0cd16b80300cd10cd20")); F.flush()
P
./run.sh draw_$2.ini; R="../ref/rx.py -p 7098"; rep() { n=$1; shift; while [ $n -gt 0 ]; do echo "$*"; echo "wait 10"; n=$((n-1)); done; }
S() { echo "$*" | tr ';' '\n' > cmd.$$; set --; while IFS= read -r l; do [ -n "$l" ] && set -- "$@" "$l"; done < cmd.$$; rm cmd.$$; $R "$@"; }
mv_() { S "$(rep $1 "mouse $2 $3 1" | tr '\n' ';')"; }   # n steps with the button held
$R "until C:" "wait 1000" "=WIN $3" "settle 2500 25000" "go 320 61" "shot ${p}_drag_a.ppm" "mouse 0 0 1"
mv_ 30 4 4; $R "shot ${p}_drag_outline.ppm" "mouse 0 0 0" "wait 700" "shot ${p}_dragged.ppm" "mouse 0 0 1"; mv_ 30 -4 -4; $R "mouse 0 0 0" "wait 700" "shot ${p}_drag_b.ppm"
$R "go 576 380" "mouse 0 0 1"; mv_ 20 4 4; $R "mouse 0 0 0" "wait 700" "shot ${p}_resized.ppm" "mouse 0 0 1"; mv_ 20 -4 -4; $R "mouse 0 0 0" "wait 700" "go 320 61" "shot ${p}_drag_c.ppm"
$R "run pbrush" "wait 2500" "alt 39" "type x" "wait 800" "go 300 200" "mouse 0 0 1"; mv_ 20 4 0; mv_ 15 0 4; mv_ 20 -4 0; mv_ 15 0 -4; mv_ 20 4 3; $R "mouse 0 0 0" "go 420 420" "mouse 0 0 1"; mv_ 12 4 -4; mv_ 12 4 4; mv_ 24 -4 0
$R "mouse 0 0 0" "wait 500" "shot ${p}_paintbrush.ppm" "alt 3e" "wait 700" "type n" "wait 1000" "go 320 61" "shot ${p}_drag_d.ppm"
if [ "$3" = /3 ]; then for g in G13 G12; do K="wait 10"; [ $g = G13 ] && K="key 1c"; $R "run command" "wait 2500" "=C:\\$g" "wait 1200" "shot ${p}_dos_$g.ppm" "alt 1c" "wait 2500" "shot ${p}_dos_${g}_window.ppm" "$K" "wait 700" "alt 1c" "wait 1500" "shot ${p}_dos_${g}_again.ppm" "type x" "wait 700" "=EXIT" "wait 2500" "shot ${p}_drag_$g.ppm"; done; fi
$R "alt 3e" "wait 800" "shot ${p}_exit_dialog.ppm" "key 1c" "wait 1500" "until C:" "shot ${p}_back_at_dos.ppm" vga "=WIN $3" "settle 2500 25000" "go 320 61" "shot ${p}_second_start.ppm" vga
for q in b c d G13 G12; do b=${p}_drag_$q.ppm; [ -f $b ] && { cmp -s ${p}_drag_a.ppm $b && echo "SAME $b" || echo "DIFFERENT $b"; }; done
$R "alt 3e" "wait 800" "key 1c" "wait 2000" "until C:"; ./stop.sh; echo DONE
