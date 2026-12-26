#!/bin/sh
# pi_run.sh quick|full <parts or ''> <folder in base> : on the Pi, in ~/vnb/x86/asmcheck/run/<name>, with the programs of build.sh. Parts: lock vectors fuzz cost
W=$1; PARTS=${2:-lock vectors fuzz cost}; B=../../base/$3; V=../../../tests/vec; OLD=../../../cpu/rec; NEW=../../rec; rc=0
chmod +x lock vectors fuzz fuzz_nt
sec() { date +%s.%N; }
took() { echo "$1 $(sec)" | awk '{printf "      (%.0f s)\n", $2 - $1}'; }
say() { echo; echo "== $*"; }
died() { [ $1 -lt 2 ] || { echo "FAIL  $2 ended with status $1$([ $1 = 124 ] && echo ' (time limit)')"; rc=1; }; }
for part in $PARTS; do t0=$(sec); case $part in
lock)
	say "1. lockstep with the trusted core over the recordings"
	if [ $W = quick ]; then
		for r in $OLD/std $OLD/enh $NEW/dos; do (timeout 100 ./lock -j 1 -o 48 -s 48 $r.rec > lock_$(basename $r).txt 2>&1; echo $? > lock_$(basename $r).rc) & done
		wait
		L="std enh dos"
	else
		for r in $OLD/std $OLD/enh $NEW/dos $NEW/dosbox; do [ $r = $NEW/dosbox ] && k=3 || k=1; timeout 600 ./lock -j 4 -o $k -s $k $r.rec > lock_$(basename $r).txt 2>&1; echo $? > lock_$(basename $r).rc; done
		L="std enh dos dosbox"
	fi
	for r in $L; do grep "^PASS\|^FAIL\|^cut \|^TROUBLE\|^      " lock_$r.txt; c=$(cat lock_$r.rc); [ $c = 0 ] || rc=1; died $c "lock $r"; done
	for r in $L; do grep -v "^PASS\|^FAIL\|^cut \|^TROUBLE\|^      " lock_$r.txt; done;;
vectors)
	say "2. single-instruction vectors"
	if [ $W = quick ]; then M="-m 8"; E=vectors_m; else M=""; E=vectors; fi
	timeout 400 ./vectors -q -k 1 -j 4 $M $V/*.vec > vectors.out 2>&1; c=$?; died $c vectors; tr -d '\f' < vectors.out > v.o; mv v.o vectors.out
	sed 's/ | [0-9.]* s.*//' vectors.out | grep "^[a-zA-Z0-9]* *[0-9]* run \|^  reference no 386: " > vectors.txt
	cmp -s vectors.txt $B/$E.txt && same=1 || same=0
	grep ^ALL vectors.txt | awk -v s=$same '{f = $6 || !s; printf "%s  %s vectors, %s failed; %s\n", f ? "FAIL" : "PASS", $2, $6, s ? "every count (undefined flags, reference no 386 ... too) as with the trusted core" : "the counts are not the trusted core'"'"'s (< candidate, > trusted):"; exit f}' || rc=1
	[ $same = 1 ] || diff vectors.txt $B/$E.txt | grep '^[<>]' | head -30
	grep -v "^ALL\|^  reference no\|^[a-z0-9]* *[0-9]* run .* 0 FAILED" vectors.out | head -60;;
fuzz)
	say "3. random instructions (12 steps a test; all six modes mixed)"
	if [ $W = quick ]; then S="1 2"; N=2500; else S="1 2 3 4 5 6 7 8"; N=10000; fi
	one() {	# <program> <file of expected states> <seed> <out> <list of the trusted core's differences>
		timeout 300 ./$1 -c -E 4 -x 1000000 -n $N -s $3 < $B/$2.bin 2>&1 | grep -av 'triple fault' > $4.out
		grep -a '^test' $4.out > $4.new
		if [ -n "$5" ]; then grep -a -A6 '^test' $B/$5.txt | sed '/^seed/d' > $4.known; awk 'NR == FNR {k[$0]; next} !($0 in k)' $4.known $4.new > $4.n2; mv $4.n2 $4.new; fi
		grep -aq '^seed' $4.out || echo "the test program died (seed $3)" >> $4.new
	}
	for s in $S; do one fuzz_nt ref_$s $s fr_$s ref_$s & [ $((s % 4)) = 0 ] && wait; done
	[ $W = quick ] || wait
	for s in $S; do one fuzz trusted_$s 10$s ft_$s "" & [ $((s % 4)) = 0 ] && wait; done; wait
	for k in r t; do
		n=$(cat f${k}_?.new | wc -l); [ $n = 0 ] && R=PASS || { R=FAIL; rc=1; }
		cat f${k}_?.out | grep -a '^seed' | awk -v r=$R -v n=$n -v k=$k '{t += $3; s += $5; a += $15; d += $(NF - 3)} END {
			printf "%s  against the %s: %d tests, %d steps; %d with a difference that the trusted core does not have", r, k == "r" ? "corrected reference (VNB386_TRAP=0)" : "trusted core (single step on)", t, s, n
			if (k == "r") printf " (%d with a known one)", d - n; print ""}'
		[ $n = 0 ] || for s in $S; do
			l=$(head -1 f${k}_$s.new); [ -n "$l" ] || continue
			case "$l" in test*) t=$(echo "$l" | sed 's/test \([0-9]*\).*/\1/'); echo "first of seed $([ $k = r ] && echo $s || echo 10$s), run again with the memory compared after every step:"
				if [ $k = r ]; then $B/fuzz_ref -f $t -n $((t + 1)) -s $s 2>/dev/null | timeout 20 ./fuzz_nt -c -f $t -n $((t + 1)) -s $s 2>&1
				else $B/fuzz_t -f $t -n $((t + 1)) -s 10$s 2>/dev/null | timeout 20 ./fuzz -c -f $t -n $((t + 1)) -s 10$s 2>&1; fi | grep -av 'triple fault\|^seed' | sed 's/^  ref  /  want /' > again.txt
				[ -s again.txt ] || { echo "  (alone it does not differ; as it was in the row of tests:)"; grep -a -F -A6 "$l" f${k}_$s.out | head -7; } > again.txt; cat again.txt;;
			*) echo "$l";; esac
			break; done
	done;;
cost)
	say "4. host (Cortex-M33) instructions for each guest instruction"
	echo "              whole recording       from 60 M on        end hash"
	for r in $OLD/std $OLD/enh $([ $W = quick ] || echo $NEW/dos $NEW/dosbox); do
		for b in T C; do timeout 100 ./lock -p $b $r.rec > p_$b.txt & done; wait
		cat p_T.txt p_C.txt | awk -v r=$(basename $r) '{a[NR] = $1; b[NR] = $2; h[NR] = $4; c[NR] = $NF; st[NR] = $5} END {
			for (i = 1; i <= 2; i++) printf "  %-7s %-9s %8.2f %12.2f %18s %s, %s cycles of the Pi\n", r, i == 1 ? "trusted" : "candidate", a[i], b[i], h[i], st[i], c[i]
			if (NR == 2 && a[1] > 0) printf "  %-7s %-9s %7.1f%% %11.1f%%   %s\n", r, "change", (a[2] / a[1] - 1) * 100, (b[2] / b[1] - 1) * 100, h[1] == h[2] ? "same end state" : "END STATE DIFFERS"
			exit !(NR == 2 && h[1] == h[2])}' || rc=1
	done
	[ $W = quick ] || for r in $OLD/std $OLD/enh $NEW/dosbox; do
		n=$(basename $r)
		for b in T C; do timeout 200 ./lock -c $b -n 32 -j 4 $r.rec > cost_$n.$b; done
		echo; python3 cost.py $n cost_$n.T cost_$n.C ${TOP:-40}
	done;;
esac; took $t0; done
echo; [ $rc = 0 ] && echo "=== ALL PASS" || echo "=== FAIL"
