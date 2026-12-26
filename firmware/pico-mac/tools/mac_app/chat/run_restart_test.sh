#!/bin/sh
# run_restart_test.sh : on the Pi, a test Mac (port 7071) with a second disk in, as from the notebook's card; then use
# Special > Restart by hand (mac.py) and see that the disk is back on the desktop. Shots rs1 (before), rs2 (Special menu open).
cd ~/vnb/spd/m8
for p in $(pgrep -f "macbenc[h] macplus_v3.rom sc8_run.img"); do kill $p; done
sleep 1
cp sc8.img sc8_run.img; cp chat.img chat_run.img
(SPEED=470 setsid nohup ./macbench macplus_v3.rom sc8_run.img - 7071 > sc.log 2>&1 </dev/null &)
sleep 38
python3 ../mac.py 7071 "ins 1 chat_run.img" "wait 6000" "shot rs1" "mv 232 10" "down" "wait 800" "mv 240 60" "wait 500" "shot rs2"
