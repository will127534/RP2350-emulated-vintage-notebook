#!/bin/sh
# all.sh : every log through replay, fuzz, bench, and x86/pc's regression on our VGA. Some minutes; prints ALLEND at the end.
cd "$(dirname "$0")"; sh build.sh
for l in modes dosboot col win_mono win_vga win_svga win_bws c_mono c_bw c_mono_big c_svga_bw_big c_mono_big_enh c_svga_bw_big_enh; do
	for o in 0 256; do echo "$l -opt $o"; ./replay $l.vlog -opt $o -every 20011 | tail -2 | cut -c1-190; done; done
for i in 41 42; do ./fuzz $i 15000; done
./bench
OUT=pcbench_vnb sh buildpc.sh && sh regresspc.sh
echo ALLEND
