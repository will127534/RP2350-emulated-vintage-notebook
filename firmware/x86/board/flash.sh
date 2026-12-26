#!/bin/bash
# flash.sh <file.elf | file.bin with file.nm beside it, for 0x10000000> : put an ELF into the RP2350's flash through the debug probe, detached;
# log in flash.log. On a notebook with Mac and PC in one flash use chooser/dual.sh instead: this one writes from the start of the flash.
cd "$(dirname "$0")"; [ -f ~/opt/env.sh ] && . ~/opt/env.sh
if pgrep -x openocd > /dev/null; then echo "an OpenOCD is running: not flashing"; exit 1; fi
[ -f "$1" ] || { echo "no $1"; exit 1; }
A=; case "$1" in *.bin) A=" 0x10000000";; *) nm "$1" > "$(basename "$1" .elf).nm";; esac # x86bench.nm, pcboot_flash.nm ...: the addresses for run.py and pc.py
setsid nohup bash -c "date; timeout 500 openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c 'adapter speed 8000' \
  -c 'init; cold_reset; program $1 verify$A; cold_reset; shutdown' 2>&1 | tee flash_full.log | grep -E 'Finished|Verified|rror'; date; echo FLASH DONE" > flash.log 2>&1 < /dev/null &
echo "flashing $1"
