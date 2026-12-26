#!/bin/bash
# imgrun.sh : every test picture with plenty of memory, then with what the modem has free (130 KB, 86 KB), then 130 KB with one fetch only
cd ~/vnb/img2; mkdir -p out
for f in pic/*; do n=$(basename $f); n=${n%.*}
  echo "== $n ($(stat -c %s $f) bytes)"
  for h in 2000000 130000 86000 62000; do
    r=$(./imgtest $f out/$n.$h.xbm $h); s=$(grep -a -m1 i_width out/$n.$h.xbm | cut -d" " -f3)x$(grep -a -m1 i_height out/$n.$h.xbm | cut -d" " -f3)
    c=""; [ $h != 2000000 ] && { cmp -s out/$n.2000000.xbm out/$n.$h.xbm && c="same bits as with plenty" || c="DIFFERENT from plenty"; }
    echo "   free $h: $s  $r  $c"
  done
  r=$(./imgtest $f out/$n.old.xbm 130000 1); s=$(grep -a -m1 i_width out/$n.old.xbm | cut -d" " -f3)x$(grep -a -m1 i_height out/$n.old.xbm | cut -d" " -f3)
  echo "   free 130000, one fetch only: $s  $r"
done
