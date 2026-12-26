#!/bin/sh
# flatpc.sh <image> <std|enh> <n> [tag] : one scripted Windows session on the whole own PC (pcbench_flat) without (n = 0) or with (1) the flat path; the
# (2: the path is gone in and out of, but the CPU not told; 5, 6: as 1 and 2 with the latch cleared at each leaving; README)
# clock is the instruction count, so both see the same. Out: flat_<mode>_<0|1><tag>/ : hash (every picture), p_*.pgm, end (registers, memory, video memory), log
cd "$(dirname "$0")"; o=flat_$2_$3$4; rm -rf $o; mkdir $o; cp --sparse=always $1 $o/hd.img; port=71$3$(( $(echo $2$4 | cksum | cut -d' ' -f1) % 10 ))
VNB_FLAT=$3 VNB_HASH=$o/hash VNB_PGM=$o/now.pgm nohup ${BIN:-./pcbench_flat} -p $port -m 8 -vga ../../vgabios.bin -hda $o/hd.img -c > $o/run.log 2>&1 < /dev/null &
pid=$!; sleep 0.5; python3 flatpc.py $port $2 $o > $o/log 2>&1; r=$?; sleep 0.3; kill $pid 2>/dev/null; rm $o/hd.img; echo "$o done $r"
