#!/bin/sh
# push.sh : this tree's x86 parts to ~/vnb/x86/setup/src on the Linux computer PI
cd "$(dirname "$0")/../../../.." && tar cf - --exclude=shots --exclude=__pycache__ pc cpu vga include ref msdos windrv setupapp board/net board/panel/wifi_link.h board/sd/test | ssh -o BatchMode=yes ${PI:-pi@raspberrypi.local} 'mkdir -p ~/vnb/x86/setup/src && cd ~/vnb/x86/setup/src && tar xf - && ln -sfn ../../tiny386 tiny386 && ln -sfn ../../vgabios.bin vgabios.bin'
