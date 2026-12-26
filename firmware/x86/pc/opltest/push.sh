#!/bin/sh
# push.sh : this tree's x86 parts to ~/vnb/x86/adlib/src on the Linux computer PI
cd "$(dirname "$0")/../.." && tar cf - pc cpu vga include msdos windrv board/audio | ssh -o BatchMode=yes ${PI:-pi@raspberrypi.local} 'mkdir -p ~/vnb/x86/adlib/src && cd ~/vnb/x86/adlib/src && tar xf -'
