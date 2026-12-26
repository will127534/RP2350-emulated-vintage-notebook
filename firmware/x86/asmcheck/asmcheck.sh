#!/bin/sh
# asmcheck.sh <folder with a candidate core> [quick|full] [extra compiler flags] : see README.md. Runs on the computer with the Arm compiler; the tests run on PI.
#   PARTS="lock vectors fuzz cost"  only these    TOP=40  lines of the cost table    KEEP=1  leave the run's folder on the Pi    TRUSTED_SRC=folder  the core to compare with (default ../cpu, its plain C loop)    PI=user@host
# Exit code 0: all passed, 1: a difference, 2: trouble (does not compile, no Pi).
[ $# -gt 0 ] || { sed -n 2,4p "$0"; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd); CAND=$1; shift; W=quick
case "$1" in quick|full) W=$1; shift;; esac
O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; D=vnb/x86/asmcheck; S=${TRUSTED_SRC:-$HERE/../cpu}; REV=$(cat "$S"/*.[chS] "$S"/*.inc | cksum | cut -d" " -f1)
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
ID=$(date +%H%M%S)_$$
sh "$HERE/build.sh" "$CAND" "$TMP" "$@" || { echo "BUILD FAILED"; exit 2; }
# the expected results: one folder on the Pi for each trusted core and version of the test programs; whoever creates it fills it, others wait
KEY=${REV}_$(cat "$HERE/fuzztest.c" "$HERE/runtests.c" "$HERE/vec.h" "$HERE/pi_base.sh" "$HERE/build/trusted/$REV/src/"* | cksum | cut -d' ' -f1); BD=$D/base/$KEY
if ! ssh $O $H "[ -f $BD/key ]"; then
	if ssh $O $H "mkdir -p $D/base $D/run && mkdir $BD 2>/dev/null"; then
		echo "making the expected results on the Pi (once for a trusted core; about 3 minutes)"
		scp -q $O "$HERE/fuzztest.c" "$HERE/../include/i386.h" "$HERE/pi_base.sh" "$TMP/vectors_t" "$TMP/fuzz_t" "$TMP/fuzz_nt_t" $H:$BD/ || { ssh $O $H "rm -rf $BD"; exit 2; }
		ssh $O $H "cd $BD || exit; nohup flock ../../run/lock sh pi_base.sh $KEY > log 2>&1 < /dev/null &"
	else echo "waiting for the expected results that another run is making on the Pi ($BD)"; fi
	n=0; while ! ssh $O $H "[ -f $BD/key ]"; do sleep 4; n=$((n + 1)); [ $n -lt 300 ] || { echo "nothing after 20 minutes: remove $BD on the Pi and try again"; exit 2; }; ssh $O $H "grep -qx failed $BD/log 2>/dev/null" && { ssh $O $H "tail -5 $BD/log; mv $BD $BD.failed"; exit 2; }; done
fi
ssh $O $H "mkdir -p $D/run/$ID" && scp -q $O "$TMP/lock" "$TMP/vectors" "$TMP/fuzz" "$TMP/fuzz_nt" "$HERE/pi_run.sh" "$HERE/cost.py" $H:$D/run/$ID/ || exit 2
echo "$CAND against $REV, $W, flags: ${*:-none}   (Pi: $D/run/$ID, log)"
# detached, one run at a time; this end only looks at the log
ssh $O $H "cd $D/run/$ID || exit; export TOP=$TOP; nohup flock ../lock sh pi_run.sh $W '$PARTS' $KEY > log 2>&1 < /dev/null &"
N=1
while :; do
	ssh $O $H "for i in 1 2 3 4 5 6 7 8 9 10; do tail -n +$N $D/run/$ID/log | head -n 5000 | grep -q . && break; sleep 1; done; tail -n +$N $D/run/$ID/log" > "$TMP/new" || { sleep 3; continue; }
	n=$(wc -l < "$TMP/new"); N=$((N + n)); [ "$n" = 0 ] || cat "$TMP/new"
	# where in the candidate's code it died
	for pc in $(sed -n 's/.*host pc=\([0-9a-f]*\) lr=\([0-9a-f]*\).*/\1 \2/p' "$TMP/new"); do
		"${ARM_GCC_BIN:-/c/Program Files (x86)/GNU Arm Embedded Toolchain/10 2021.10/bin}/arm-none-eabi-addr2line" -f -e "$TMP/lock" 0x$pc | tr '\r\n' '  ' | sed "s/^/  $pc: /"; echo; done
	cat "$TMP/new" >> "$TMP/all"
	grep -q '^===' "$TMP/new" && break
done
[ -n "$KEEP" ] || ssh $O $H "rm -rf $D/run/$ID"
grep -q '^=== ALL PASS' "$TMP/all"
