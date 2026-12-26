#!/bin/sh
# flatcmp.sh <std|enh> [a b] : two runs of flatpc.sh (default 0 and 1) against each other
cd "$(dirname "$0")"; a=flat_$1_${2:-0}; b=flat_$1_${3:-1}
echo "pictures: $(wc -l < $a/hash) and $(wc -l < $b/hash), lines that differ: $(diff $a/hash $b/hash | grep -c '^[<>]'), different ones among them: $(cut -d' ' -f2 $a/hash | sort -u | wc -l)"
[ $(diff $a/hash $b/hash | wc -l) = 0 ] || diff $a/hash $b/hash | head -3
k=0; for p in $a/p_*.pgm; do cmp -s $p $b/${p##*/} && k=$((k+1)) || echo "DIFFERENT ${p##*/}"; done; echo "shots equal: $k of $(ls $a/p_*.pgm | wc -l)"
for e in end_box end_box2 end; do [ -f $a/$e ] || continue
cmp -s $a/$e $b/$e || cmp -l $a/$e $b/$e | awk '{ o = $1 - 1; if (n++ < 6) printf "%s %x: %s %s (octal)\n", o < 112 ? "register block" : o < 8388720 ? "RAM" : "video memory plane " (o - 8388720) % 4 ", address", o < 112 ? o : o < 8388720 ? o - 112 : int((o - 8388720) / 4), $2, $3 } END { print n " bytes of '$e' differ" }'
cmp -s $a/$e $b/$e && echo "$e: state equal ($(stat -c %s $a/$e) bytes: registers, memory, video memory)"
done
grep -o 'instructions [0-9]*' $a/log | tail -1; grep -o 'instructions [0-9]*' $b/log | tail -1
for d in $a $b; do echo "$d: $(grep calls: $d/run.log | tail -1)"; done
