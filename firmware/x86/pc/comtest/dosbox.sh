#!/bin/sh
# dosbox.sh: COMT.COM in a DOS box of Windows in enhanced mode, 38400 and 115200; Windows then handles IRQ 4 and passes it on
cd "$(dirname "$0")"; X="python3 ../xc.py 7170"
for d in ${1:-3 1}; do sh start.sh -mips 4
  $X 'until 20 C:\>' 'type win /3\n' 'wait 14000' 'down 38' 'key 21' 'up 38' 'wait 500' 'key 13' 'wait 1500' 'type c:\command.com\n' 'until 15 Microsoft Corp' "type comt $d\\n" 'until 60 4000 ' 'wait 500' text com > t.out
  echo "divisor $d: PC says $(grep -o '4000 [0-9A-F]* [0-9A-F]* [0-9A-F]*' t.out | tail -1); $(grep '^until 60' t.out); $(tail -1 t.out); modem: $(grep GO: modem.log)"
done
