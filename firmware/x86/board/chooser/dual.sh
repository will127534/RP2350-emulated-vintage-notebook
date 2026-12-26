#!/bin/bash
# dual.sh <folder> all | pc | mac | chooser | mac_back | solo | solo_back   : put what dual.py wrote into the notebook's flash, detached; log in dual.log
#   all: everything, 4-5 min   pc: a new PC in its place   mac: a new Mac around the PC (only if pc.at did not move), with the chooser's sector that knows its reset handler   chooser: a new chooser and the first sector that points to it (forgets the last choice)
#   mac_back: RECOVERY, the Mac's own first sector: the chooser is out of the way, the notebook starts the Mac (seconds)
#   solo / solo_back: the chooser in front of a PC that lies at the start of the flash, and away again (seconds)
# One user of the debug probe at a time. A Mac that is running: put its card disks away first, this is a hard reset.
cd "$(dirname "$0")"; [ -f ~/opt/env.sh ] && . ~/opt/env.sh; d=$1
if pgrep -x openocd > /dev/null; then echo "an OpenOCD is running: not flashing"; exit 1; fi
p() { [ -f "$d/$1" ] || { echo "no $d/$1"; exit 1; }; P="$P program $d/$1 verify $2;"; }
case "$2" in
all) p dual.bin 0x10000000;;
pc) p pc.bin $(cat $d/pc.at);;
mac) p mac_lo.bin 0x10000000; p mac_hi.bin $(cat $d/mac_hi.at); p chooser.bin 0x10fe0000;;
chooser) p chooser.bin 0x10fe0000; p vector.bin 0x10000000;;
mac_back) p mac_back.bin 0x10000000;;
solo) p chooser.bin 0x10fe0000; p solo.bin 0x10000000;;
solo_back) p solo_back.bin 0x10000000;;
*) sed -n 2,7p "$0"; exit 1;;
esac
setsid nohup bash -c "date; timeout 600 openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c 'adapter speed 8000' \
  -c 'init; cold_reset; $P cold_reset; shutdown' 2>&1 | tee dual_full.log | grep -E 'Finished|Verified|rror|ismatch'; date; echo FLASH DONE" > dual.log 2>&1 < /dev/null &
echo "flashing"
