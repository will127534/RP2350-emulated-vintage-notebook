#!/bin/sh
# run_beep_test.sh : on the Pi, a test Mac (port 7071) from the 8 MB boot disk, for the Sound control panel / Simple Beep test
cd ~/vnb/spd/m8
for p in $(pgrep -f "macbenc[h] macplus_v3.rom sc8_run.img"); do kill $p; done
sleep 1
cp sc8.img sc8_run.img
(SPEED=470 setsid nohup ./macbench macplus_v3.rom sc8_run.img - 7071 > sc.log 2>&1 </dev/null &)
sleep 38
python3 ../mac.py 7071 "shot bp1"
