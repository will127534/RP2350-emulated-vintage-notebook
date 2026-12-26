#!/bin/sh
# regresspc.sh : x86/pc's regress.sh on a copy, port 7095, with pcbench_vnb (buildpc.sh), in ../reg; panel pictures reg/p_*.pgm
cd "$(dirname "$0")/.."; P="$(cd ../pc && pwd)"; ln -sfn ../vgabios.bin vgabios.bin; mkdir -p reg; cd reg
for f in regress.sh start.sh biostest.py xc.py; do sed 's/7094/7095/g;s#${BIN:-./pcbench} "$@"#${BIN:-./pcbench} -p 7095 "$@"#' $P/$f > $f; done
for f in fdd bt hw_base hw_win_installed; do [ -f $f.img ] || cp $P/$f.img .; done; cp $P/bt_good.txt .; chmod +x *.sh
export VNB_PGM=panel.pgm; ./regress.sh ../test/pcbench_vnb
# the panel's picture of enhanced mode, and Windows in use
cp hw_win_installed.img rg.img; BIN=../test/pcbench_vnb ./start.sh -hda rg.img
python3 xc.py 7095 'until 20 C:\>' 'type win /3\n' 'wait 12000' 'shot rg_enh.ppm' stat; cp panel.pgm p_enh.pgm; kill $(cat run.pid); rm rg.img; echo REGDONE
