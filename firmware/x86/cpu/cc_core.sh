#!/bin/sh
# cc_core.sh <out.o> [compiler flags] : the core as ONE relocatable Cortex-M33 object.
# With -DVNB386_ASM=1 among the flags the loop is fast.S; without it the C loop. OPT= replaces -O2.
D=$(cd "$(dirname "$0")" && pwd); G="${ARMGCC:-${ARM_GCC_BIN:-/c/Program Files (x86)/GNU Arm Embedded Toolchain/10 2021.10/bin}/arm-none-eabi-}"
out=$1; shift; T=$(mktemp -d)
F="-mcpu=cortex-m33 -mthumb -mfloat-abi=soft -g -w -DNDEBUG -I$D -I$D/../include -ffunction-sections"
"${G}gcc" $F ${OPT:--O2} "$@" -c -o "$T/c.o" "$D/vnb386.c" || exit 1
case " $* " in *VNB386_ASM=1*)
	"${G}gcc" $F -O1 "$@" -S -o - "$D/asm_offsets.c" | sed -n 's/^@@ \([A-Za-z0-9_]*\) \(.*\)$/#define \1 \2/p' > "$T/asm_offsets.h" || exit 1
	"${G}gcc" $F "$@" -I"$T" -c -o "$T/s.o" "$D/fast.S" || exit 1
	"${G}ld" -r -o "$out" "$T/c.o" "$T/s.o" || exit 1;;
*)	cp "$T/c.o" "$out";;
esac
rm -r "$T"
