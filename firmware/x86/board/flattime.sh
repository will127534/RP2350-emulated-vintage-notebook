#!/bin/bash
# flattime.sh: Windows starts with the flat path off and on, two runs each; Enter to the last change of the picture
for k in 1 2; do for w in s 3; do for f in 0 1; do
  python3 pc.py ram go flat=$f run=9000 "C:\\>|win /$w\\n"; sleep 1; python3 pc.py ram wait 60 > w.txt
  python3 pc.py ram log > l.txt; echo "flat=$f win/$w $(awk '/typed/{t=$1} /last change/{e=$0} END{split(e,q," "); printf "%.3f s", q[1]-t}' l.txt), $(grep -o '[0-9.]* M/s inside' w.txt), $(grep flat w.txt)"
  python3 pc.py ram shot f_${f}_$w.pbm > /dev/null; python3 pc.py ram flat
done; done; done; md5sum f_?_?.pbm; echo ALLDONE
