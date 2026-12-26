#!/bin/bash
# boardtest.sh (in a folder with pc.py, probe.py, sndstat.py, ovl.py, chkdisk.py and the .bin + .nm beside it): Windows starts timed with and
# without the sound driver, then recordings from the headphone jack by the USB line recorder (its gain down, put back at the end)
cd ~/vnb/x86/sound/b; B=~/vnb/x86/board; X="python3 pc.py ram"; CH=../src/x86/pc/sndtest/wavcheck.py
fl() { $B/flash.sh $1; sleep 2; until grep -q "FLASH DONE" $B/flash.log; do sleep 1; done; grep -E "Verified|rror" $B/flash.log; }
line() { arecord -q -D plughw:CARD=Device,DEV=0 -f S16_LE -r 48000 -c 1 -d $1 l_$2.wav; }
M="amixer -q -c Device"; back() { $M cset numid=8 20; $M cset numid=9 on; }; trap back EXIT
fresh() { $X go run=0 'C:\>|'; sleep 4; python3 ovl.py ram $B/img/hd.img ~/vnb/x86/sound/hd_test.img; }
T() { $X go keep=1 run=9000 "C:\\>|win /$1\\n"; sleep 1; $X wait 60 > w.txt; $X log > l.txt
 echo "$2 win/$1 $(awk '/typed/{t=$1} /last change/{e=$0} END{split(e,q," "); printf "%.3f s", q[1]-t}' l.txt), $(grep -o '[0-9.]* M/s inside' w.txt)"; }
until mkdir $B/.boardlock 2>/dev/null; do sleep 0.5; done; echo "sound $(($(date +%s) + 720))" > $B/.boardlock/who; echo TAKEN; date
if ! python3 chkdisk.py; then $B/boardlock.sh release sound; echo S3 END; exit; fi
fl $PWD/pcboot_ram.bin; sleep 4
for w in 3 s; do fresh; T $w "driver, fresh disk,"; T $w "driver, again,"; done
$X go run=0 'C:\>|'; sleep 4; for w in 3 3 s s; do T $w "no driver, disk kept,"; done
fresh; $M cset numid=9 off; $M cset numid=8 0
for p in tone sb14; do line 8 q$p & sleep 0.5; $X go keep=1 run=4000 "C:\\>|$p\\n"; wait; done
line 14 qwin & sleep 0.5; $X go keep=1 run=0 'C:\>|win /3\n'; wait; $X sound
fl $B/base/pcboot_ram.bin; $B/boardlock.sh release sound; date
for f in qtone qsb14 qwin; do python3 $CH l_$f.wav 100 400 | cut -c1-330; done; echo S3 END
