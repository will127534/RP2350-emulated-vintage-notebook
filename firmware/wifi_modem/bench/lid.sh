#!/bin/bash
# lid.sh <tag> [0|1|2] : the lid switch as the firmware sees it; with a number, force it (0 = the switch decides, 1 = shut, 2 = open)
cd ~/vnb; . ~/opt/env.sh
if pgrep -x openocd > /dev/null; then echo "an OpenOCD is running: not touching the board"; exit 1; fi
F=0x$(nm $1.elf | awk '$3=="lid_debug_force"{print $1}'); S=0x$(nm $1.elf | awk '$3=="lid_debug_state"{print $1}')
B=0x$(nm $1.elf | awk '$3=="kbd_bl_target"{print $1}'); P=0x$(nm $1.elf | awk '$3=="debug_guest_pc"{print $1}')
W=""; [ -n "$2" ] && W="c0 write_memory $F 32 [list $2]; sleep 1500;"
timeout 15 openocd -f ap.cfg -c 'adapter speed 8000' -c "$W set v [c0 read_memory 0xd0000004 32 1]; echo \"LID pin [expr {(\$v >> 17) & 1}] (1 = open) force [c0 read_memory $F 32 1] state [c0 read_memory $S 32 1] (bit 0 = shut, bits 8.. = power state) keyboard light [c0 read_memory $B 32 1] pc [c0 read_memory $P 32 1]\"; sleep 700; echo \"LID pc again [c0 read_memory $P 32 1]\"" -c shutdown 2>&1 | grep LID
