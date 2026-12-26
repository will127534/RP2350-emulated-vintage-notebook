#!/bin/sh
# build.sh [cpu file or folder ...] : the repeatable PC (cosim.c) in ./build:
#   build/ref     tiny386's interpreter with the patches of mkref.py (CONTRACT.md section 1)
#   build/fast    the same behind tiny386's own fast path (USE_FAST=y)
#   build/census  build/ref that counts instructions (-C)
#   build/new     the CPU given as argument: C files, or a folder (all its *.c but test*.c); e.g. ../cpu/vnb386.c
# With an argument build/fast is not compiled again. CPUFLAGS="..." is added to the new CPU's compile line;
# default -DVNB386_TRAP=0: the reference has no single-step trap (CONTRACT.md 2).
set -e
cd "$(dirname "$0")"; T=${TINY386:-../tiny386}; B=build; mkdir -p $B tmp
CF="-O2 -g -w -I$T"
WRAP="-Wl,--wrap=time,--wrap=clock_gettime,--wrap=usleep,--wrap=malloc,--wrap=cpui386_raise_irq,--wrap=i8259_read_irq,--wrap=cpui386_new"
DEV="ini i8259 i8254 ide vga vgafont i8042 misc adlib ne2000 i8257 sb16 pcspk pc pci"
for f in $DEV; do
	[ $B/$f.o -nt $T/$f.c ] || gcc $CF -DI386_ENABLE_FPU -c -o $B/$f.o $T/$f.c &
done; wait
OBJ=""; for f in $DEV; do OBJ="$OBJ $B/$f.o"; done
gcc $CF -c -o $B/cosim.o cosim.c
link() { out=$1; shift; gcc -o $B/$out.tmp "$@" $OBJ $WRAP -lm; mv $B/$out.tmp $B/$out; }
newer() { [ ! -f "$1" ] || [ mkref.py -nt "$1" ] || [ census.h -nt "$1" ] || [ $T/i386.c -nt "$1" ]; }
if newer $B/i386_ref.o; then
	python3 mkref.py $T $B/refsrc
	gcc $CF -DI386_ENABLE_FPU -c -o $B/i386_ref.o $B/refsrc/i386.c &
	gcc $CF -I. -DI386_ENABLE_FPU -DCOSIM_CENSUS -c -o $B/i386_census.o $B/refsrc/i386.c &
	gcc $CF -c -o $B/fpu.o $T/fpu.c
	wait
fi
gcc $CF -DCOSIM_CENSUS -c -o $B/cosim_census.o cosim.c
link ref $B/cosim.o $B/i386_ref.o $B/fpu.o
link census $B/cosim_census.o $B/i386_census.o $B/fpu.o
if [ $# = 0 ] && newer $B/i386_fast.o; then   # (several minutes)
	gcc $CF -DI386_ENABLE_FPU -DUSE_FAST -c -o $B/i386_fast.o $B/refsrc/fast/fast.c
fi
[ -f $B/i386_fast.o ] && link fast $B/cosim.o $B/i386_fast.o $B/fpu.o
if [ $# != 0 ]; then
	SRC=""
	for a in "$@"; do
		if [ -d "$a" ]; then for c in "$a"/*.c; do case "$(basename "$c")" in *test*) ;; *) SRC="$SRC $c";; esac; done
		else SRC="$SRC $a"; fi
	done
	[ -d ../include ] && INC=../include || INC=$T
	gcc -O2 -g -w -I${INCLUDE:-$INC} -I$T ${CPUFLAGS:--DVNB386_TRAP=0} -o $B/new.tmp $SRC $B/cosim.o $OBJ $WRAP -lm
	mv $B/new.tmp $B/new
fi
ls -l $B/ref $B/fast $B/census $B/new 2>/dev/null || true
