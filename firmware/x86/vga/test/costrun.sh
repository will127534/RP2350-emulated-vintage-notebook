#!/bin/sh
# costrun.sh : actions.py at 3 million instructions a second for x86/ref's images (on copies): mono, 640 x 480 x 16, 800 x 600 x 16
cd "$(dirname "$0")"; export REF_MIPS=3
for k in ${K:-mono bw mono_big svga_bw_big}; do
	cp ../../ref/hd_win31_$k.img run_c.img; sed "s/fda = boot.img/hda = run_c.img/" boot.ini > c.ini
	sh start.sh c.ini c_$k$S.vlog; echo "== $k"; timeout 600 python3 actions.py 7095 ${M:-/s}; python3 ../../pc/xc.py 7095 quit; sleep 1
done; echo COSTDONE
