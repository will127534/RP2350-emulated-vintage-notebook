#!/bin/sh
# dostest.sh: COMT.COM at 9600, 38400 and 115200, on a machine of 4 and of 20 instructions a microsecond. What the PC printed (bytes, sum,
# interrupts, deepest its ring was), the machine's time, and what the modem saw
cd "$(dirname "$0")"; X="python3 ../xc.py 7170"
for m in ${MIPS:-4 20}; do for d in c 3 1; do
  sh start.sh -mips $m; $X 'until 20 C:\>' "type comt $d\\n" 'until 60 4000 ' 'wait 500' text > t.out 2>&1
  a=$(sed -n 's/^until 20.* at \([0-9.]*\) s.*/\1/p' t.out); b=$(sed -n 's/^until 60.* at \([0-9.]*\) s.*/\1/p' t.out)
  echo "mips $m, divisor $d: PC says $(grep -o '4000 [0-9A-F]* [0-9A-F]* [0-9A-F]*' t.out | tail -1); prompt at $a s, ready at $b s; modem: $(grep GO: modem.log)"
done; done
