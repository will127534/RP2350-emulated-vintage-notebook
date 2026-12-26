#!/bin/sh
# sync.sh <mkcom.py's folder> : this tree's machine, VGA and core to the Pi (~/vnb/x86/fpu/w), pcbench_fpu built there
cd "$(dirname "$0")/../.."; O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; D=vnb/x86/fpu/w
ssh $O $H "mkdir -p $D && cd $D && ln -sfn ../../tiny386 tiny386 && ln -sfn ../../vgabios.bin vgabios.bin"
tar cf - --exclude shots --exclude __pycache__ cpu include pc vga | ssh $O $H "tar xf - -C $D" && scp -q $O "$1"/F?.COM $H:$D/pc/fputest/ || exit 1
ssh $O $H "cd $D/vga/test && rm -rf po && OUT=pcbench_fpu CPUFLAGS=-DVNB386_FPU=1 sh buildpc.sh ../../cpu/vnb386.c && ls -la pcbench_fpu"
