#!/bin/bash
# imgcmp.sh : the converter before band decoding and now, each test picture at 130 KB and 86 KB free
cd ~/vnb/img2; mkdir -p cmp
for f in pic/*; do n=$(basename $f); n=${n%.*}
  for h in 130000 86000; do
    a=$(./imgtest_old $f cmp/$n.$h.before.xbm $h | cut -d"|" -f1); b=$(./imgtest $f cmp/$n.$h.now.xbm $h | cut -d"|" -f1-2)
    echo "$n free $h: before: $a| now: $b"
  done
done
