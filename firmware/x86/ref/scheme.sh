#!/bin/sh
# scheme.sh <image> <new image> <letter> <how many times> : choose a colour scheme in Control Panel > Color by its first letter
# (m 2 = Monochrome, l 1 = LCD Default Screen Settings) on a copy of the image, and leave Windows properly
cd "$(dirname "$0")"; ./stop.sh; cp $1 $2; sed "s/^hda.*/hda = $2/" ${1%.img}.ini > ${2%.img}.ini; ./run.sh ${2%.img}.ini
n=$4; k=; while [ $n -gt 0 ]; do k="$k$3"; n=$((n-1)); done
./rx.py "until C:" "wait 1000" "=WIN /3" "settle 2500 20000" "run control color" "wait 1500" "type $k" "wait 500" "shot shots/scheme.ppm" "key 1c" "wait 2500" "alt 3e" "wait 1000" "key 1c" "wait 4000" text; ./stop.sh
python3 fat16.py get $2 WINDOWS/CONTROL.INI | sed -n 1,3p
