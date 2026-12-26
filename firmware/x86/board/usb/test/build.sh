#!/bin/sh
# build.sh (in a folder of its own, e.g. ~/vnb/x86/usb/sim): pcbench with the simulated USB port, and TinyUSB with the same changes as in the firmware. Needs beside it: tinyusb/src of the
# Pico SDK, usb/ and input/ (this tree's), pc/ (this tree's ../../pc), and ~/vnb/x86/pc built once (its objects of tiny386)
cd "$(dirname "$0")"; P=~/vnb/x86/pc; T=~/vnb/x86/tiny386; U=tinyusb/src; mkdir -p o tusb
python3 usb/patch_tusb.py tinyusb tusb || exit 1
W="-O2 -g -std=gnu11 -w -Werror=implicit-function-declaration -Werror=int-conversion"
I="-Iusb/test/shim -Iusb -Iinput -Ipc -I$T -I$U -I$U/host -DCFG_TUSB_MCU=OPT_MCU_NONE -DCFG_TUSB_DEBUG=0 -DCFG_TUSB_OS=OPT_OS_NONE -DUSB_SIM=1"
for f in tusb/usbh.c $U/tusb.c $U/common/tusb_fifo.c $U/host/hub.c $U/class/hid/hid_host.c $U/class/msc/msc_host.c usb/usb_host.c usb/usb_hid.c usb/usb_disk.c usb/test/sim.c input/input.c; do
	gcc $W $I -c -o o/$(basename $f .c).o $f || exit 1; done
for f in machine kbc bios video_ref; do gcc $W -Ipc -I$T -c -o o/$f.o pc/$f.c || exit 1; done
gcc $W -Ipc -I$T -include usb/test/hook.h -c -o o/pcbench.o pc/pcbench.c || exit 1
CPU=$P/o/cpu____cpu_vnb386_c.o; [ -f $CPU ] || CPU=$P/o/cpu____tiny386_i386_c.o; echo "CPU: $CPU"
gcc -o simbench o/*.o $P/o/vga.o $P/o/vgafont.o $P/o/pci.o $CPU -lpthread && echo built
