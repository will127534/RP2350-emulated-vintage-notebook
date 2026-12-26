#!/bin/sh
# run_model_menu_test.sh : on the Pi, a test Mac (port 7071) with a placeholder key file and Chat started from chat.img
# (build that one with build_chat_app.py --models ... so that the Model menu has names: the test Mac has no modem to fetch a list)
cd ~/vnb/spd/m8
for p in $(pgrep -f "macbenc[h] macplus_v3.rom sc8_run.img"); do kill $p; done
sleep 1
printf "# placeholder for the simulator, not a key\r\nsk-test_PLACEHOLDER-not-a-real-key\r\n" > "Chat Key.txt"   # stands for the file on the SD card
cp sc8.img sc8_run.img; cp chat.img chat_run.img
(SPEED=470 setsid nohup ./macbench macplus_v3.rom sc8_run.img - 7071 > sc.log 2>&1 </dev/null &)
sleep 38
python3 ../mac.py 7071 "ins 1 chat_run.img" "wait 5000" "dbl 760 97" "wait 5000" "dbl 79 122" "wait 7000" "shot mm1" "mv 140 10" "down" "wait 800" "mv 150 30" "wait 600" "shot mm2"
