#!/bin/sh
# build.sh <candidate folder> <out folder> [extra compiler flags] : the Cortex-M33 programs, made with arm-none-eabi-gcc (its folder in ARM_GCC_BIN).
# <folder>/cc_core.sh <out.o> [flags] makes the candidate as one relocatable object; without it <folder>/vnb386.c is compiled as in ../cpu/m33.sh.
# <folder>/acc_flags: compiler flags that acc.c needs to see the same struct CPUI386 (only if they are not in vnb386.h).
set -e
HERE=$(cd "$(dirname "$0")" && pwd); CAND=$(cd "$1" && pwd); mkdir -p "$2"; OUT=$(cd "$2" && pwd); shift 2
BIN="${ARM_GCC_BIN:-/c/Program Files (x86)/GNU Arm Embedded Toolchain/10 2021.10/bin}"; P="$BIN/arm-none-eabi-"
CPU="-mcpu=cortex-m33 -mthumb -mfloat-abi=soft"; CF="$CPU -O2 -g -w -DNDEBUG"; LX="-I$HERE/compat -I$HERE -I$HERE/../include"
LD="$CPU -nostartfiles -static -Wl,-Ttext=0x100000,-z,max-page-size=65536,-e,_start"
core() {	# <folder> <out.o> [flags]
	d=$1; o=$2; shift 2
	if [ -f "$d/cc_core.sh" ]; then sh "$d/cc_core.sh" "$o" "$@"; else "${P}gcc" $CF "$@" -I"$d" -I"$HERE/../include" -c -o "$o" "$d/vnb386.c"; fi
}
prefixed() {	# <folder> <core.o> <prefix> <out.o> [flags] : core and acc.c in one object, every global name with the prefix
	d=$1; c=$2; p=$3; o=$4; shift 4; AF=""; [ -f "$d/acc_flags" ] && AF=$(cat "$d/acc_flags")
	"${P}gcc" $CF "$@" $AF -I"$d" -I"$HERE" -I"$HERE/../include" -c -o "$OUT/$p.acc.o" "$HERE/acc.c"
	"${P}ld" -r -o "$OUT/$p.both.o" "$c" "$OUT/$p.acc.o"
	"${P}nm" -g --defined-only "$OUT/$p.both.o" | tr -d '\r' | awk -v p=$p '{print $NF, p $NF}' > "$OUT/$p.syms"
	"${P}objcopy" --redefine-syms="$OUT/$p.syms" "$OUT/$p.both.o" "$o"
}
# The trusted core: the plain C loop of the folder in TRUSTED_SRC (default ../cpu), built without VNB386_ASM. Made once for each state of its files:
# build/trusted/<checksum>/{src,core.o,core_nt.o}. Made aside and moved, so that two runs do not meet half of it.
S=${TRUSTED_SRC:-$HERE/../cpu}; REV=$(cat "$S"/*.[chS] "$S"/*.inc | cksum | cut -d" " -f1); TR="$HERE/build/trusted/$REV"
if [ ! -f "$TR/core_nt.o" ]; then
	N="$OUT/newtr"; rm -rf "$N"; mkdir -p "$N/src" "$HERE/build/trusted"
	cp "$S"/*.[chS] "$S"/*.inc "$N/src/"
	"${P}gcc" $CF -I"$N/src" -I"$HERE/../include" -c -o "$N/core.o" "$N/src/vnb386.c"
	"${P}gcc" $CF -DVNB386_TRAP=0 -I"$N/src" -I"$HERE/../include" -c -o "$N/core_nt.o" "$N/src/vnb386.c"
	mv "$N" "$TR" 2>/dev/null || [ -f "$TR/core_nt.o" ]
fi
core "$CAND" "$OUT/core.o" "$@" &
core "$CAND" "$OUT/core_nt.o" "$@" -DVNB386_TRAP=0 &
"${P}gcc" $CF $LX -c -o "$OUT/lock.o" "$HERE/lock.c" &
"${P}gcc" $CF $LX -c -o "$OUT/lnx.o" "$HERE/lnx.c" &
wait
[ -f "$OUT/core.o" ] && [ -f "$OUT/core_nt.o" ] || { echo "the candidate does not compile"; exit 2; }
prefixed "$CAND" "$OUT/core.o" C_ "$OUT/cand.o" "$@"
prefixed "$TR/src" "$TR/core.o" T_ "$OUT/T.o"
"${P}gcc" $LD -o "$OUT/lock" "$OUT/lock.o" "$OUT/lnx.o" "$OUT/T.o" "$OUT/cand.o"
"${P}gcc" $CF $LX $LD -o "$OUT/vectors" "$HERE/runtests.c" "$OUT/lnx.o" "$OUT/core.o" &
"${P}gcc" $CF $LX $LD -o "$OUT/fuzz" "$HERE/fuzztest.c" "$OUT/lnx.o" "$OUT/core.o" &
"${P}gcc" $CF $LX $LD -o "$OUT/fuzz_nt" "$HERE/fuzztest.c" "$OUT/lnx.o" "$OUT/core_nt.o" &
# the same programs with the trusted core: they give the expected results
"${P}gcc" $CF $LX $LD -o "$OUT/vectors_t" "$HERE/runtests.c" "$OUT/lnx.o" "$TR/core.o" &
"${P}gcc" $CF $LX $LD -o "$OUT/fuzz_t" "$HERE/fuzztest.c" "$OUT/lnx.o" "$TR/core.o" &
"${P}gcc" $CF $LX $LD -o "$OUT/fuzz_nt_t" "$HERE/fuzztest.c" "$OUT/lnx.o" "$TR/core_nt.o" &
wait
[ -f "$OUT/lock" ] && [ -f "$OUT/vectors" ] && [ -f "$OUT/fuzz" ] && [ -f "$OUT/fuzz_nt" ]
