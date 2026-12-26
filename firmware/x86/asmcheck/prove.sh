#!/bin/sh
# prove.sh <folder for copies and logs> [quick|full] [names ...] : does the check find errors? Copies of the trusted core that must pass (built in
# other ways) and copies with one planted error each (plant.py) that must fail. One log for each in <folder>/logs; the result lines on stdout.
cd "$(dirname "$0")" || exit 2; F=$1; W=${2:-quick}; shift; [ $# -gt 0 ] && shift; mkdir -p "$F/logs"
SRC=${TRUSTED_SRC:-../cpu}
python plant.py "$F/bugs" > "$F/list.txt" || exit 2
[ $# -gt 0 ] || set -- ok_O1_shared ok_Os ok_tlb7 $(sed 's/ .*//' "$F/list.txt" | tr -d '\r')
for n in "$@"; do
	case $n in
	ok_O1_shared) sh asmcheck.sh $SRC $W -O1 -DVNB386_THREADED=0;;
	ok_Os) sh asmcheck.sh $SRC $W -Os;;
	ok_tlb7) sh asmcheck.sh $SRC $W -DVNB386_TLB_BITS=7;;
	*) sh asmcheck.sh "$F/bugs/$n" $W;;
	esac > "$F/logs/$n.$W.txt" 2>&1
	echo "== $n: exit $?"; grep "$n " "$F/list.txt"; grep '^PASS\|^FAIL\|^cut \|^FIRST\|^TROUBLE' "$F/logs/$n.$W.txt" | cut -c1-230
done
