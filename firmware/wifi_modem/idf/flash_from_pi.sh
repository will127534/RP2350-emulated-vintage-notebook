#!/bin/bash
# flash_from_pi.sh : the ESP-IDF modem (bootloader, partition table, app) onto the notebook's ESP32; NVS (0x9000) is left alone
# the build to flash: build_notebook here -> ~/vnb/idf on the Pi (2026-12-22: this copy was a separate hand step, and a flash
# without it wrote the previous build again)
D="$(cd "$(dirname "$0")" && pwd)/build_notebook"
scp -q "$D/bootloader/bootloader.bin" "$D/partition_table/partition-table.bin" "$D/wifi_modem.bin" pi@raspberrypi.local:vnb/idf/ || exit 1
ssh -o BatchMode=yes pi@raspberrypi.local 'cd ~/vnb; sudo chmod a+rw /dev/ttyAMA0 2>/dev/null; ./espen.sh 0; sleep .2; pinctrl set 18 op dl; ./espen.sh 1; sleep .5; venv/bin/esptool --chip esp32c3 -p /dev/ttyAMA0 -b 460800 --before no-reset --after no-reset write-flash --flash-mode dio --flash-freq 40m --flash-size 4MB 0x0 idf/bootloader.bin 0x8000 idf/partition-table.bin 0x10000 idf/wifi_modem.bin 2>&1 | tr "\r" "\n" | grep -E "rror|Wrote|verified"; pinctrl set 18 ip pu; stty -F /dev/ttyAMA0 115200 raw -echo; (timeout 12 cat /dev/ttyAMA0 > /tmp/espboot.log &); sleep .2; ./espen.sh 0; sleep .3; ./espen.sh 1; sleep 12; strings /tmp/espboot.log | grep -vE "^.{0,3}$" | tail -15'
