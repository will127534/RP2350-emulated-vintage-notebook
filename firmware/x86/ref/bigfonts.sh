#!/bin/sh
# bigfonts.sh <image> <new image> : a copy with the larger 8514 system fonts (120 dots an inch) in place of the VGA ones (96)
set -e; cd "$(dirname "$0")"; F="python3 fat16.py"; ./stop.sh; cp $1 $2; sed "s/^hda.*/hda = $2/" ${1%.img}.ini > ${2%.img}.ini; ./run.sh ${2%.img}.ini
./rx.py "until C:" "wait 1000" "=CD \\WINSRC" "=EXPAND 8514SYS.FO_ C:\\WINDOWS\\SYSTEM\\8514SYS.FON" "wait 800" "=EXPAND 8514FIX.FO_ C:\\WINDOWS\\SYSTEM\\8514FIX.FON" "wait 800" "=EXPAND 8514OEM.FO_ C:\\WINDOWS\\SYSTEM\\8514OEM.FON" "wait 800" "=EXPAND SSERIFF.FO_ C:\\WINDOWS\\SYSTEM\\SSERIFF.FON" "wait 800" "=EXPAND SERIFF.FO_ C:\\WINDOWS\\SYSTEM\\SERIFF.FON" "wait 800" "=EXPAND COURF.FO_ C:\\WINDOWS\\SYSTEM\\COURF.FON" "wait 800" "=EXPAND SYMBOLF.FO_ C:\\WINDOWS\\SYSTEM\\SYMBOLF.FON" "wait 800" "=EXPAND SMALLF.FO_ C:\\WINDOWS\\SYSTEM\\SMALLF.FON" "wait 800" "wait 2000" text; ./stop.sh
$F get $2 WINDOWS/SYSTEM.INI s.tmp; sed 's/^fonts.fon=.*/fonts.fon=8514sys.fon\r/;s/^fixedfon.fon=.*/fixedfon.fon=8514fix.fon\r/;s/^oemfonts.fon=.*/oemfonts.fon=8514oem.fon\r/' s.tmp > SYSTEM.INI
# the same for the fonts of icon titles, lists and dialogs (MS Sans Serif and so on), which SETUP lists in WIN.INI [fonts]
$F get $2 WINDOWS/WIN.INI s.tmp; sed 's/SSERIFE.FON/SSERIFF.FON/I;s/=SERIFE.FON/=SERIFF.FON/I;s/COURE.FON/COURF.FON/I;s/SYMBOLE.FON/SYMBOLF.FON/I;s/SMALLE.FON/SMALLF.FON/I;s/(VGA res)/(8514\/a res)/' s.tmp > WIN.INI
$F put $2 WINDOWS SYSTEM.INI WIN.INI; sed -n '/^\[fonts\]/,/^\[/p' WIN.INI; rm WIN.INI; grep -i "\.fon=" SYSTEM.INI; rm s.tmp SYSTEM.INI
