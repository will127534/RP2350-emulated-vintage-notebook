#!/bin/sh
# regress.sh [program, default ./pcbench] : about a minute. Needs test disks that are not included: fdd.img (a DOS floppy), hw_base.img (DOS on a hard
# disk), hw_win_installed.img (Windows installed by hand on it), bt.img (made by biostest.py). Pictures: rg_*.ppm. Every line must say ok; the BIOS results must equal bt_good.txt.
cd "$(dirname "$0")"; export BIN=${1:-./pcbench}; X="python3 xc.py 7094"
one() { name=$1; shift; echo "$name: $($X "$@" | grep -E 'SEEN|^until' | sed 's/ of the host//;s/.*-> //' | tr '\n' ';')"; }
./start.sh -fda fdd.img; one "floppy DOS" 'until 20 A:\>' 'type dir\n' 'until 5 bytes free' 'type mem\n' 'until 5 Extended'
cp fdd.img rg.img; ./start.sh -novga -fda rg.img; one "own INT 10h" 'until 20 A:\>' 'type echo kept > k.txt\n' 'wait 1500'
./start.sh -fda rg.img; one "floppy write kept" 'until 20 A:\>' 'type type k.txt\n' 'until 5 kept'
cp hw_win_installed.img rg.img; ./start.sh -hda rg.img; one "standard mode, and out" 'until 20 C:\>' 'type win /s\n' 'wait 12000' 'shot rg_std.ppm' 'down 38' 'key 3e' 'up 38' 'wait 800' 'key 1c' 'until 10 C:\>'
./start.sh -hda rg.img; one "enhanced mode, DOS box, and out" 'until 20 C:\>' 'type win /3\n' 'wait 12000' 'shot rg_enh.ppm' 'down 38' 'key 21' 'up 38' 'wait 300' 'key 13' 'wait 700' 'type c:\command.com\n' 'until 15 Microsoft Corp' 'type exit\n' 'wait 3000' 'down 38' 'key 3e' 'up 38' 'wait 800' 'key 1c' 'until 10 C:\>'
cp hw_base.img rg.img; ./start.sh -fda bt.img -hda rg.img; python3 biostest.py run 7094 | grep -v '^#' > bt_now.txt; cmp bt_now.txt bt_good.txt && echo "BIOS calls: ok"
kill $(cat run.pid); rm -f rg.img
