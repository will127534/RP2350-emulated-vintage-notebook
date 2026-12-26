#!/bin/sh
# figures.sh : instruction counts and rates of the reference, three times each
cd "$(dirname "$0")"
sed 's/^hda.*//' floppy.ini > f_floppy.ini
for i in 1 2 3; do
 for c in "f_floppy.ini Floppy A:" "hd_dos.ini Hard C:"; do set -- $c; ./run.sh $1; echo "== $1"; ./rx.py "seen Booting from $2" "seen $3\\>" "wait 500" stat "wait 3000" stat; done
 for m in /S /3; do cp hd_win31.img fig.img; sed 's/hd_dos/fig/' hd_dos.ini > fig.ini; ./run.sh fig.ini; echo "== WIN $m"
 ./rx.py "seen C:\\>" "wait 500" "ftype WIN $m" stat "ftype \\n" "settle 2500 30000" stat "wait 4000" stat "run notepad" stat; done
done
./stop.sh; rm -f fig.i* f_floppy.ini
