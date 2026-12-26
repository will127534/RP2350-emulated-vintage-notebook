#!/bin/sh
# record.sh <out> <end> <ini> [cosim options, e.g. -e events] : make a recording for replay.c. Run co.sh once before
cd "$(dirname "$0")/co"; B=build; OUT=$1; N=$2; INI=$3; shift 3
W="-Wl,--wrap=time,--wrap=clock_gettime,--wrap=usleep,--wrap=malloc,--wrap=cpui386_raise_irq,--wrap=i8259_read_irq,--wrap=cpui386_new,--wrap=cpui386_step"
O=""; for f in ini i8259 i8254 ide vga vgafont i8042 misc adlib ne2000 i8257 sb16 pcspk pc pci cosim; do O="$O $B/$f.o"; done
gcc -O2 -w -I.. -I../../include -c -o $B/record.o ../record.c && gcc -O1 -w -I.. -I../../include -c -o $B/vnb_rec.o ../vnb386.c && gcc -o $B/s_rec $B/vnb_rec.o $O $B/record.o $W -lm && \
REC=$OUT ./$B/s_rec $INI -n $N "$@" > /dev/null 2>&1; ls -l $OUT
