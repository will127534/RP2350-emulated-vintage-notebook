#!/bin/sh
# own.sh : our machine (x86/pc) with our CPU (x86/cpu) at 800 x 600 for the pictures: built from copies in ownpc/, then the driver is tried on it
cd "$(dirname "$0")"; rm -rf ownpc; mkdir ownpc; cp ../pc/*.c ../pc/*.h ../pc/build.sh ../cpu/*.c ../cpu/*.h ../cpu/*.inc ownpc/; cd ownpc
sed -i 's/^#define W 720/#define W 800/;s/^#define H 480/#define H 600/' pcbench.c; sed -i 's|\.\./tiny386|../../tiny386|g' build.sh; OUT=pcown ./build.sh vnb386.c || exit 1
cd ..; mkdir -p shots; ./stop.sh; cp ${1:-hd_win31_mono800.img} own.img; ls -la ownpc/pcown
nohup ./ownpc/pcown -p 7098 -m 8 -vga ../vgabios.bin -hda own.img -c > run.log 2>&1 < /dev/null & echo $! > run.pid; sleep 0.5
R="python3 ../pc/xc.py 7098"
$R 'until 60 C:\>' 'type win /3\n' 'wait 15000' 'shot shots/own_enh_program_manager.ppm' 'down 38' 'key 21' 'up 38' 'wait 500' 'shot shots/own_enh_menu.ppm' 'type r' 'wait 800' 'type notepad\n' 'wait 2500' 'type Our own CPU and PC, 800 x 600 mono' 'wait 500' 'shot shots/own_enh_notepad.ppm' stat
