#!/bin/sh
# speed.sh <end> [cosim options: ini, -e events] : the same repeatable run on tiny386's interpreter, on its "fast" variant and
# on ours; prints the speed inside cpui386_step (-O2 for all). Uses the objects of co/build: run co.sh once, and
# (cd co && TINY386=../../tiny386 ./build.sh) once for the fast variant.
cd "$(dirname "$0")/co"; B=build; N=$1; INI=${2:-floppy.ini}; shift; [ $# -gt 0 ] && shift
W="-Wl,--wrap=time,--wrap=clock_gettime,--wrap=usleep,--wrap=malloc,--wrap=cpui386_raise_irq,--wrap=i8259_read_irq,--wrap=cpui386_new,--wrap=cpui386_step"
O=""; for f in ini i8259 i8254 ide vga vgafont i8042 misc adlib ne2000 i8257 sb16 pcspk pc pci cosim; do O="$O $B/$f.o"; done
gcc -O2 -I.. -I../../include -c -o $B/steptime.o ../steptime.c
[ $B/vnb.o -nt ../vnb386.c ] && [ $B/vnb.o -nt ../loop.inc ] && [ $B/vnb.o -nt ../ops.inc ] && [ -z "$CPUFLAGS" ] || gcc -O2 -g -w -I.. -I../../include $CPUFLAGS -c -o $B/vnb.o ../vnb386.c
gcc -no-pie -o $B/s_ref $B/i386_ref.o $B/fpu.o $O $B/steptime.o $W -lm
gcc -no-pie -o $B/s_fast $B/i386_fast.o $B/fpu.o $O $B/steptime.o $W -lm
[ -z "$CPUFLAGS" ] || touch -d 2000-01-01 $B/vnb.o
gcc -no-pie -o $B/s_new $B/vnb.o $O $B/steptime.o $W -lm
for p in ${P:-ref fast new}; do printf "%-5s" $p; ./$B/s_$p $INI -n $N "$@" 2>&1 >/dev/null | grep steptime; done
