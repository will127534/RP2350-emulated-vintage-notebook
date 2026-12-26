#!/bin/sh
# build.sh [ref|cpu|fast|orig|gen ...] : into build/. No argument: gen, ref, orig and cpu (fast takes minutes, ask for it).
#   gen   the generator on REF (tiny386 with cosim's patches P1-P19, made here from ../cosim/mkref.py)
#   ref   the runner on REF             orig  on tiny386's i386.c as it is (but get_state gives the next EIP, patch P7)
#   fast  on REF behind tiny386's fast path     ofast  the same without the patches (but P7)
#   cpu   on $CPUDIR/vnb386.c (../cpu)   strict  on ours with VNB386_STRICT=1
set -e
cd "$(dirname "$0")"; T=../tiny386; B=build; C=${CPUDIR:-../cpu}; mkdir -p $B
[ $# = 0 ] && set -- gen ref orig cpu
W="-w -O2 -g -I$T"
if [ ! -f $B/refsrc/i386.c ] || [ ../cosim/mkref.py -nt $B/refsrc/i386.c ]; then python3 ../cosim/mkref.py $T $B/refsrc; rm -f $B/i386_ref.o $B/i386_fast.o; fi
if [ ! -f $B/origsrc/i386.c ]; then	# P7 only: without it get_state tells where the last instruction started
	mkdir -p $B/origsrc/fast; cp $T/fast/* $B/origsrc/fast/; cp $T/i386ins.def $B/origsrc/
	sed 's/^\tstate->ip = cpu->ip;/\tstate->ip = cpu->next_ip;/' $T/i386.c > $B/origsrc/i386.c; ! cmp -s $T/i386.c $B/origsrc/i386.c; fi
obj() { [ -f $B/i386_$1.o ] || gcc $W -c -o $B/i386_$1.o $3 $2; }
for t in "$@"; do case $t in
gen)   obj ref $B/refsrc/i386.c; gcc $W -D_GNU_SOURCE -o $B/gen gen.c $B/i386_ref.o;;
ref)   obj ref $B/refsrc/i386.c; gcc $W -D_GNU_SOURCE -o $B/run_ref runtests.c $B/i386_ref.o;;
orig)  obj orig $B/origsrc/i386.c; gcc $W -D_GNU_SOURCE -o $B/run_orig runtests.c $B/i386_orig.o;;
fast)  obj fast $B/refsrc/fast/fast.c -DUSE_FAST; gcc $W -D_GNU_SOURCE -o $B/run_fast runtests.c $B/i386_fast.o;;
ofast) obj ofast $B/origsrc/fast/fast.c -DUSE_FAST; gcc $W -D_GNU_SOURCE -o $B/run_ofast runtests.c $B/i386_ofast.o;;
cpu)   gcc -w -O2 -g -D_GNU_SOURCE -I../include -I$C -I$T $CPUFLAGS -o $B/run_cpu runtests.c $C/vnb386.c;;
strict) gcc -w -O2 -g -D_GNU_SOURCE -I../include -I$C -I$T -DVNB386_STRICT=1 -o $B/run_strict runtests.c $C/vnb386.c;;
esac; done
