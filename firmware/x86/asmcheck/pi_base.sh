#!/bin/sh
# pi_base.sh <key> : on the Pi, in ~/vnb/x86/asmcheck/base/<key>. The expected results, made once for a trusted core: random tests on the corrected reference
# (tiny386 with ../cpu/fuzzref.py, linked from ~/vnb/x86/cpu/co/build) and on the trusted core, and the trusted core's own list of differences.
set -e; trap 'echo failed' EXIT
B=../../../cpu/co/build; N=10000
gcc -O2 -w -I. -o fuzz_ref fuzztest.c $B/i386_fz.o $B/fpu.o -lm
chmod +x vectors_t fuzz_t fuzz_nt_t
for s in 1 2 3 4 5 6 7 8; do echo $s; done | xargs -P 4 -I@ sh -c "
	./fuzz_ref -E 4 -n $N -s @ > ref_@.bin 2>/dev/null
	./fuzz_nt_t -c -E 4 -x 1000000 -n $N -s @ < ref_@.bin 2>&1 | grep -v 'triple fault' > ref_@.txt
	./fuzz_t -E 4 -n $N -s 10@ > trusted_@.bin 2>/dev/null"
./vectors_t -s -j 4 ../../../tests/vec/*.vec | sed 's/ | [0-9.]* s.*//' > vectors.txt
./vectors_t -s -m 8 -j 4 ../../../tests/vec/*.vec | sed 's/ | [0-9.]* s.*//' > vectors_m.txt
echo $1 > key.new; mv key.new key; trap - EXIT; echo ok
