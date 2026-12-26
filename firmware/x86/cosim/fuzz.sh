#!/bin/sh
# fuzz.sh <first seed> <last seed> [modes] [end] : random-instruction ROMs (gen_fuzz.py) on REF and NEW (default build/ref build/new).
# A line for each run; the details of the ones that differ are kept in fuzz_out/. KEEP=1 stops at the first difference.
cd "$(dirname "$0")"; REF=${REF:-build/ref}; NEW=${NEW:-build/new}; END=${4:-2e6}; bad=0; n=0
mkdir -p fuzz_out; D=/dev/shm/fuzz_$$; mkdir -p $D
for m in ${3:-real pm16 pm32 pg16 pg32 v86 us16 us32}; do
	i=$1
	while [ $i -le $2 ]; do
		python3 gen_fuzz.py $i $m $D > /dev/null || exit 2
		n=$((n + 1))
		if python3 cosim.py $END -a $REF -b $NEW -i $D/fuzz_${m}_$i.ini -c 5e4 -H -t 10 -k 2 > $D/log 2>&1; then echo "$m $i equal$(grep -q "ended before" $D/log && echo ", until the reference gave up or the guest was stuck")"
		else bad=$((bad + 1)); cp $D/log fuzz_out/${m}_$i.txt; echo "$m $i $(grep -m1 -E '^DIFFERENT|^then|ended early|stands still|Error' $D/log | cut -c1-230)"; [ -n "$KEEP" ] && break 2; fi
		rm -f $D/fuzz_*; i=$((i + 1))
	done
done
rm -rf $D; echo "$n runs of $END, $bad different"
