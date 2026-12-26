#!/bin/sh
# run_apps_test.sh <apps image> : on the Pi, a test Mac (port 7071) with a fresh boot disk; the apps image goes in as a second disk
cd ~/vnb/spd/m8
for p in $(pgrep -f "macbenc[h] macplus_v3.rom sc8_run.img"); do kill $p; done
sleep 1
cp sc8.img sc8_run.img; cp "$1" apps_new.img
(SPEED=470 setsid nohup ./macbench macplus_v3.rom sc8_run.img - 7071 > sc.log 2>&1 </dev/null &)
sleep 38
python3 ../mac.py 7071 "ins 1 apps_new.img" "wait 30000" "shot d1" "pc"
