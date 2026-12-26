#!/bin/bash
# kbload.sh : load the keyboard firmware the notebook carries, no hands. Holds the keyboard STM32's BOOT0 (KB_R3, Pi GPIO21)
# high, has the notebook send the keyboard its restart command over USB (LED report 0xF0, kb1shot.tcl), lets BOOT0 go as
# soon as the notebook's loader (src/kbd_dfu.c) sees the ROM bootloader, and follows the loader to its end.
# The STM32F042's bootloader looks at BOOT0 again after a jump from the application and leaves if it is low (seen 2026-12-21).
. ~/opt/env.sh; cd ~/vnb
st() { timeout 10 openocd -f ap.cfg -c 'adapter speed 8000' -f kb.tcl 2>&1 | grep '^KB i2c' | sed -n 's/.*usb-loader state \([0-9]*\).*/\1/p'; }
pinctrl set 21 op dh; echo "BOOT0 high $(date +%T)"
timeout 10 openocd -f ap.cfg -c 'adapter speed 8000' -f kb1shot.tcl >/dev/null 2>&1
rel=0
for i in $(seq 1 40); do
  s=$(st)
  if [ -n "$s" ] && [ "$s" -ge 1 ] && [ $rel = 0 ]; then pinctrl set 21 ip pn; rel=1; echo "BOOT0 released $(date +%T), loader state $s"; fi
  if [ "$s" = 5 ] || [ "$s" = 9 ]; then echo "END $(date +%T) loader state $s"; break; fi
  sleep 1
done
pinctrl set 21 ip pn; echo "last state $s"
