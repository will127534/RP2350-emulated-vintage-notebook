#!/bin/bash
# slowcard.sh <tag> <seconds> : restart the notebook with the start-up look at the SD card held back by <seconds> (as a card
# does that is asked right after power-on), and print the start's progress every 2 s. Reads only: nothing is halted.
cd ~/vnb; . ~/opt/env.sh
if pgrep -x openocd > /dev/null; then echo "an OpenOCD is running"; exit 1; fi
timeout 60 python3 nbdrive.py 'click 760 150' 'wait 600' 'cmd y' 'wait 4000' 'click 760 98' 'wait 600' 'cmd y' 'wait 4000' > /dev/null
S=$(timeout 20 openocd -f ap.cfg -c 'adapter speed 8000' -f sd.tcl 2>&1 | grep '^SD' | cut -c1-48)
case "$S" in *"images 0"*) ;; *) echo "disks still mounted ($S): no reset"; exit 1;; esac
D=0x$(nm $1.elf | awk '$3=="sd_peek_test_delay"{print $1}'); B=0x$(nm $1.elf | awk '$3=="sd_disks_boot"{print $1}')
C=0x$(nm $1.elf | awk '$3=="debug_core1_stage"{print $1}'); P=0x$(nm $1.elf | awk '$3=="debug_guest_pc"{print $1}')
[ "$2" -gt 0 ] && timeout 10 openocd -f ap.cfg -c 'adapter speed 8000' -c "c0 write_memory $D 32 [list [expr {0x51ee9000 + $2}]]" -c shutdown 2>&1 | grep -i rror
timeout 30 openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c 'adapter speed 8000' -c 'init; cold_reset; shutdown' 2>&1 | grep -i rror
T0=$(date +%s%N)
for i in $(seq 1 ${3:-16}); do
  echo "$(( ($(date +%s%N) - T0) / 1000000 )) ms: $(timeout 10 openocd -f ap.cfg -c 'adapter speed 8000' -c "echo \"card look [c0 read_memory $B 32 3] core1 stage [c0 read_memory $C 32 1] Mac pc [c0 read_memory $P 32 1] halted [expr {([c0 read_memory 0xe000edf0 32 1] >> 17) & 1}]\"" -c shutdown 2>&1 | grep 'card look')"
  sleep 1.6
done
