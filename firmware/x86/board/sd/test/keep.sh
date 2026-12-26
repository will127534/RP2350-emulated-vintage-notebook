#!/bin/bash
# keep.sh (in a folder ~/vnb/x86/sd/board with pc.py, typ.py and the .nm file; boardlock.sh, not included, lets one script at a time use the probe: NOLOCK=1): what is saved on C: is there after a cold reset; resets and a power-off in the middle of writing
cd ~/vnb/x86/sd/board; L=~/vnb/x86/board/boardlock.sh; R=~/vnb/x86/board/reset.sh; P="python3 pc.py ram"; T="python3 typ.py"
part=$1; [ "$NOLOCK" ] || $L take sd 12 || exit 1
[ "$2" ] && ./fl.sh $2
case $part in
dos)	$P go run=0 'C:\>|md keep\n' 'C:\>|cd keep\n' 'KEEP>|copy ..\autoexec.bat a.txt\n' 'copied|dir ..\dos > dir.txt\n' 'C:\>|cd \\n'; sleep 14
	$P text | tail -9; $P sd | tail -6; $R; sleep 4; echo "--- after the cold reset"; $P go run=0 'C:\>|type c:\keep\a.txt\n' 'REM|dir c:\keep\n'; sleep 8; $P text | tail -14; $P sdcheck /KEEP/A.TXT /KEEP/DIR.TXT;;
win)	sleep 6; $P sdcheck /WINDOWS/PROGMAN.INI | tail -22; $P go run=0 'C:\>|win /3\n'; sleep 14
	$T @alt+f r @wait1 'notepad c:\keep\n.txt' @enter @wait3 @enter @wait1 'Saved on the SD card' @enter @alt+f s @wait2; $P shot n1.pbm; $T @alt+f4 @wait1 @alt+o s @wait1 @alt+f4 @wait1 @enter @wait4; $P text | tail -4; $P sd | tail -6
	$R; sleep 14; echo "--- after the cold reset, Windows by itself"; $P sdcheck /KEEP/N.TXT /WINDOWS/PROGMAN.INI; $T @alt+f r @wait1 'notepad c:\keep\n.txt' @enter @wait3; $P shot n2.pbm; $T @alt+f4;;
burst)	for k in 1 2 3 4 5 6; do $P go run=0 'C:\>|copy c:\windows\*.exe c:\keep\n'; python3 burst.py $((k * 611)) $([ $k = 6 ] && echo stop)
		$R; sleep 4; echo "--- reset $k"; $P go run=0 'C:\>|ver\n'; sleep 4; $P sdcheck; done;;
esac
$P sd list | tail -11; $R; [ "$NOLOCK" ] || $L release sd; echo KEEPDONE
