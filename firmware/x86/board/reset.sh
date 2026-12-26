#!/bin/bash
# reset.sh : cold reset through the debug probe (OpenOCD from PATH; ~/opt/env.sh is read first if there), the firmware starts as after power-on
cd "$(dirname "$0")"; [ -f ~/opt/env.sh ] && . ~/opt/env.sh
if pgrep -x openocd > /dev/null; then echo "an OpenOCD is running"; exit 1; fi
timeout 60 openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "adapter speed 8000" -c "init; cold_reset; shutdown" 2>&1 | grep -iE "error"
