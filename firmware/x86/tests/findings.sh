#!/bin/sh
# findings.sh : build $CPUDIR/vnb386.c (../cpu) into the runner, run every vec/*.vec, write FINDINGS.md (replaced).
cd "$(dirname "$0")"; C=${CPUDIR:-../cpu}
sum=$(cat $C/vnb386.c $C/vnb386.h $C/*.inc | md5sum | cut -c1-12)
./build.sh cpu > build/log_cpu 2>&1 || { echo "does not compile:"; cat build/log_cpu; exit 2; }
O=/dev/shm/vnb_findings_$$
build/run_cpu -q -k 2 vec/*.vec > $O; rc=$?
{
echo "# FINDINGS: ../cpu/vnb386.c against the instruction vectors"
echo
echo "Written by \`findings.sh\` $(date '+%Y-%m-%d %H:%M'), replaced at every run. CPU under test: \`vnb386.c\` $(stat -c %s $C/vnb386.c) bytes, md5 $(md5sum < $C/vnb386.c | cut -c1-12);"
echo "with \`vnb386.h\` and the \`.inc\` files together md5 $sum. Vectors recorded from REF (tiny386 + \`cosim/mkref.py\`, md5 $(md5sum < ../cosim/mkref.py | cut -c1-12))."
echo
echo "FAILED = registers, defined flags, memory, I/O or count differ from REF where REF is a 386. Not counted as failed, but listed at the end:"
echo "vectors where REF is known not to be a 386 (there, *differing* is right if you follow the manual), results Intel leaves undefined, 486+ instructions."
echo "Repeat one: \`build/run_cpu -i <number> vec/<group>.vec\`; one instruction: \`-n \"RETF\"\`. README.md explains the rest."
echo
echo '```'
grep "run .*passed" $O | sed 's/failed but not counted: //'
grep "reference no 386: " $O
echo '```'
echo
echo "## Failures, by group and instruction (two examples each)"
echo
echo '```'
awk '/run .*passed/ { g = $1; next } /reference no 386: / { next } { if (g != "") { print "=== " g; g = "" } print }' $O | cut -c1-420 | head -1500 | grep . || echo "none"
echo '```'
echo
echo "## The same files built with VNB386_STRICT=1"
echo
echo "REF checks no limits or rights, so it cannot judge this build in full. An extra #TS #NP #SS #GP is counted under \"reference no 386\" here (\`-S\`)."
echo "The numbers that count are those \"that record it\": exceptions worked out from the manual's rules by the generator. FAILED needs reading by hand (README.md)."
echo
echo '```'
if ./build.sh strict > build/log_strict 2>&1; then build/run_strict -S -s vec/*.vec | grep "^ALL\|reference no 386: " | sed 's/failed but not counted: //'; else echo "does not compile"; fi
echo '```'
} > FINDINGS.md
rm -f $O; grep "^ALL" FINDINGS.md; exit $rc
