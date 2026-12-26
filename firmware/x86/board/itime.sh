#!/bin/bash
# itime.sh: Windows starts, fast 0 and 1, without and with keyboard and trackpad
for b in noin ram; do
 pgrep -x openocd && exit 1
 ./flash.sh pcboot_$b.bin; until grep -q "FLASH DONE" flash.log; do sleep 1; done; grep -c Verified flash.log; sleep 1
 for k in 1 2; do for f in 0 1; do for w in s 3; do
  python3 pc.py $b go fast=$f run=9000 "C:\\>|win /$w\\n"; sleep 1; python3 pc.py $b wait 60 | head -1
  python3 pc.py $b log > l.txt; echo "$b fast=$f win/$w $(awk "/typed/{t=\$1} /last change/{e=\$0} END{split(e,q,\" \"); printf \"%.3f s\", q[1]-t}" l.txt)"
  python3 pc.py $b shot e_${b}_${f}_$w.pbm
 done; done; done; done; echo ALLDONE
