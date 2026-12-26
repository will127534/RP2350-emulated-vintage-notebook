#!/bin/sh
# sync.sh [command] : from the PC: copy this folder's sources to the Pi, then run a command there in test/
S="-o BatchMode=yes"; P=${PI:-pi@raspberrypi.local}; D="$(cd "$(dirname "$0")/.." && pwd)"
ssh $S $P 'mkdir -p ~/vnb/x86/vga/test' && scp -q $S "$D"/*.[ch] $P:vnb/x86/vga/ && scp -q $S "$D"/test/*.[ch] "$D"/test/*.sh "$D"/test/*.py $P:vnb/x86/vga/test/ || exit 1
[ -n "$1" ] && ssh $S $P "cd ~/vnb/x86/vga/test && $1"
