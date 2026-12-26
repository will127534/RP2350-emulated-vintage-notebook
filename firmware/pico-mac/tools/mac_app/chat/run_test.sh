#!/bin/sh
# run_test.sh [boot image] : on the Pi, start a test Mac (port 7071) with a fresh copy of the boot disk and the chat disk
cd ~/vnb/spd/m8
for p in $(pgrep -f "macbenc[h] macplus_v3.rom sc8_run.img"); do kill $p; done
sleep 1
cp ${1:-sc8.img} sc8_run.img; cp chat.img chat_run.img
(SPEED=470 setsid nohup ./macbench macplus_v3.rom sc8_run.img chat_run.img 7071 > sc.log 2>&1 </dev/null &)
sleep 38
python3 ../mac.py 7071 "ins 1 chat_run.img" "wait 4000" "dbl 760 97" "wait 5000" "dbl 79 122" "wait 7000" "shot c4"
