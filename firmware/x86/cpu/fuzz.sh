#!/bin/sh
# fuzz.sh [-n] <tests> [seed] [more options for both: -m mode ...] : random instruction test against the reference of fuzzref.py; -n: no build. Run co.sh once before.
# Exit code 0: no difference
cd "$(dirname "$0")"; B=co/build
if [ "$1" = -n ]; then shift; else
	if [ ! -f $B/i386_fz.o ] || [ fuzzref.py -nt $B/i386_fz.o ] || [ $B/refsrc/i386.c -nt $B/i386_fz.o ]; then
		python3 fuzzref.py $B/refsrc $B/fzsrc && gcc -O2 -w -I$B/fzsrc -I../tiny386 -DI386_ENABLE_FPU -c -o $B/i386_fz.o $B/fzsrc/i386.c || exit 2
	fi
	gcc -O2 -w -I. -I../include -c -o $B/fuzz.o fuzztest.c && gcc -o $B/fuzz_ref $B/fuzz.o $B/i386_fz.o $B/fpu.o -lm && gcc -O1 -g -w -I. -I../include -DVNB386_TRAP=0 $CPUFLAGS -o $B/fuzz_new $B/fuzz.o vnb386.c || exit 2
fi
N=$1; S=${2:-1}; shift; [ $# -gt 0 ] && shift
./$B/fuzz_ref -n $N -s $S "$@" | ./$B/fuzz_new -c -n $N -s $S "$@"
# -d test:step in the options also leaves both memories in /dev/shm/fz_ref, fz_new; show how they differ:
case "$*" in *-d*) cmp -l /dev/shm/fz_ref /dev/shm/fz_new | awk '{printf "  mem %05x: %s %s (octal, ref ours)\n", $1-1, $2, $3}' | head -20;; esac
