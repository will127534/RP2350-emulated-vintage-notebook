#!/bin/sh
# count.sh <ini> </S or /3> <out> : what the driver asks of the VGA, action by action (reftrace, vgatrace.c)
cd "$(dirname "$0")"; ./stop.sh; cp ${1%.ini}.img count.img; sed "s/^hda.*/hda = count.img/" $1 > count.ini; rm -f vgatrace.txt; ./run.sh count.ini ./reftrace; R="../ref/rx.py -p 7098"
D() { kill -USR1 $(cat run.pid); $R "wait 100"; sed "s/^/  /" vgatrace.txt > v.$$; { echo "=== $1"; cat v.$$; } >> $OUT; rm v.$$ vgatrace.txt; }
OUT=$3; : > $OUT; $R "until C:" "wait 1000"; D "DOS boot" > /dev/null; : > $OUT
$R "=WIN $2" "settle 2500 25000"; D "WIN $2 to an idle Program Manager"; $R "wait 3000"; D "3 s idle"
$R "mouse 1 0 0" "wait 300"; D "pointer moved once"
i=0; while [ $i -lt 5 ]; do $R "mouse 4 2 0" "mouse 4 2 0" "mouse 4 2 0" "mouse 4 2 0" "mouse 4 2 0" "mouse 4 2 0" "mouse 4 2 0" "mouse 4 2 0" "mouse 4 2 0" "mouse 4 2 0"; i=$((i+1)); done; D "pointer moved 50 times"
$R "alt f" "wait 500"; D "File menu opened"; $R "key 01" "key 01" "wait 500"; D "File menu closed"
$R "run notepad" "wait 500"; D "Run dialog, Notepad opened"; $R "type The quick brown fox jumps over the lazy dog" "wait 300"; D "43 letters typed in Notepad"
$R "alt 3e" "wait 500" "type n" "wait 700"; D "Notepad closed"
$R "run write readme.wri" "wait 2000" "alt 39" "type x" "wait 1000"; D "Write opened, full screen"; $R "key e051" "wait 1200"; D "one page down in full-screen Write"
$R "key e050" "wait 800"; D "cursor down"; $R "alt 3e" "wait 1500"; D "Write closed"
if [ $2 = /3 ]; then $R "run command" "wait 3000"; D "DOS box, full screen"; $R "=EXIT" "wait 2500"; D "back in Windows"; fi
./stop.sh
