#!/bin/bash
# sdtime.sh "<sd=.. ahead=..>" ...: Windows starts, Enter to the last change of the picture, for each setting
for o in "$@"; do for w in s 3; do
  python3 pc.py ram go $o run=9000 "C:\\>|win /$w\\n"; sleep 1; python3 pc.py ram wait 60 > w.txt
  python3 pc.py ram log > l.txt; echo "$o win/$w $(awk '/typed/{t=$1} /last change/{e=$0} END{split(e,q," "); printf "%.3f s", q[1]-t}' l.txt), $(grep -o 'disk [0-9.]* %' w.txt), $(grep -o 'disk calls.*' w.txt)"
  python3 pc.py ram sd | grep -E "^C:|^card (read|writ)|^rep"; python3 pc.py ram shot t.pbm > /dev/null; md5sum < t.pbm
done; done
