#!/bin/sh
# run_menubar_key_test.sh : on the Pi, a test Mac (port 7071) built with the menu bar strip and the key file service; Chat on a second disk
cd ~/vnb/spd/m8
for p in $(pgrep -f "macbenc[h] macplus_v3.rom sc8_run.img"); do kill $p; done
sleep 1
printf "# placeholder for the simulator, not a key\r\nsk-test_PLACEHOLDER-not-a-real-key\r\n" > "Chat Key.txt"   # stands for the file on the SD card
cp sc8.img sc8_run.img; cp chat.img chat_run.img
(SPEED=470 setsid nohup ./macbench macplus_v3.rom sc8_run.img - 7071 > sc.log 2>&1 </dev/null &)
sleep 38
python3 ../mac.py 7071 "shot mb0" "bat 407 0" "wifi 3" "shot mb1" "bat 412 371" "wifi 4" "shot mb2" "bat 0 355" "wifi 0" "shot mb3" "bat 0 0" "wifi 1" "shot mb4" "bat 398 0" "wifi 2" "ins 1 chat_run.img" "wait 5000" "shot mb5"
