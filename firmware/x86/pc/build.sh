#!/bin/sh
# build.sh [CPU source file [extra compiler options]] : pcbench on a Linux computer. Without an argument the CPU is
# tiny386's i386.c. OUT=<name> gives the program another name. Only what changed is compiled (i386.c takes a minute).
cd "$(dirname "$0")"; T=../tiny386; I=../tiny386; CPU=${1:-$T/i386.c}; OPT=$2
W="-Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter"
mkdir -p o
for f in machine kbc bios pcbench; do gcc -O2 -std=gnu99 $W -DPC_PORTSTAT -I$I -c -o o/$f.o $f.c || exit 1; done
gcc -O2 -w -I$T -c -o o/video_ref.o video_ref.c || exit 1
t() { o=o/$1.o; [ $o -nt $T/$1.c ] || gcc -O2 -w -I$T -DI386_ENABLE_FPU -c -o $o $T/$1.c || exit 1; }
for f in vga vgafont pci; do t $f; done			# the stand-in VGA; it refers to pci.c, never used
c=o/cpu_$(echo "$CPU$OPT" | tr -c 'A-Za-z0-9\n' _).o
[ $c -nt $CPU ] || gcc -O2 -w -I$T $OPT -c -o $c $CPU || exit 1
gcc -o ${OUT:-pcbench} o/machine.o o/kbc.o o/bios.o o/pcbench.o o/video_ref.o o/vga.o o/vgafont.o o/pci.o $c && size o/machine.o o/kbc.o o/bios.o
# the reference PC with the cost front-end (refcost.c), only when asked for: ./build.sh; REFCOST=1 ./build.sh
if [ -n "$REFCOST" ]; then
	L="i386 fpu ini i8259 i8254 ide vga vgafont i8042 misc adlib ne2000 i8257 sb16 pcspk pc pci"
	for f in $L; do t $f; done
	gcc -O2 -w -I$T -DI386_ENABLE_FPU -o refcost refcost.c $(for f in $L; do echo o/$f.o; done) -lm
fi
