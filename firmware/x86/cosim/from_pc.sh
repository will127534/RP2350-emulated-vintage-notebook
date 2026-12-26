#!/bin/sh
# from_pc.sh [end] [cosim.py options] : from another computer. Copies ../cpu and ../include as they are now into the Pi's
# cosim/cpu_copy, builds build/new from them and compares with the reference, e.g.
#   ./from_pc.sh 4e8 -e ev_dos.txt -f FINDINGS.md
# FINDINGS.md lives on the Pi and is copied back here afterwards (new entries at its end).
cd "$(dirname "$0")"
O="-o BatchMode=yes"; PI=${PI:-pi@raspberrypi.local}
[ $# = 0 ] && set -- 4e8 -e ev_dos.txt
scp -q $O *.c *.h *.py *.sh *.ini *.txt $PI:vnb/x86/cosim/ 2>/dev/null
tar cf - -C .. cpu include | ssh $O $PI "cd ~/vnb/x86/cosim && rm -rf cpu_copy && mkdir cpu_copy && tar xf - -C cpu_copy && chmod +x *.sh *.py && \
  INCLUDE=cpu_copy/include CPUFLAGS='$CPUFLAGS' ./build.sh cpu_copy/cpu/vnb386.c && md5sum cpu_copy/cpu/*.* && ./run.sh $*"
r=$?
scp -q $O $PI:vnb/x86/cosim/FINDINGS.md . 2>/dev/null
exit $r
