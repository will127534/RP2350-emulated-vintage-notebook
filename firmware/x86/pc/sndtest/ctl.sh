#!/bin/bash
# ctl.sh <3|s> [image]: Control Panel > Sound, the Test button for the chosen sound (Asterisk: chord.wav) and the default one (ding.wav); then a full-screen DOS
# box with a beep
cd "$(dirname "$0")"; m=$1; IMG=${2:-~/vnb/x86/sound/hd_sound.img}
alt() { echo "down 38|key $1|up 38"; }
IFS='|'; set -- $(echo "until 60 C:\\>|type win /$m\\n|wait 13000|$(alt 21)|wait 500|type r|wait 900|type control\\n|wait 2500|type s|wait 500|shot w_ctl1.ppm|key 1c|wait 2500|shot w_ctl2.ppm|wav w_ctl.wav|$(alt 14)|wait 2500|$(alt 12)|key 50|wait 300|$(alt 14)|wait 2500|shot w_ctl3.ppm|wav -|key 01|wait 800|$(alt 3e)|wait 1000|$(alt 21)|wait 500|type r|wait 900|type command.com\\n|wait 5000|wav w_box.wav|type echo |down 1d|key 22|up 1d|type \\n|wait 2500|text|wav -"); unset IFS
./run.sh $IMG "$@" | grep -v '> ok$'; python3 wavcheck.py w_ctl.wav 200; python3 wavcheck.py w_box.wav 200
