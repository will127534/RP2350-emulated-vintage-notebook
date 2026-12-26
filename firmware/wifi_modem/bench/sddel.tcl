# sddel.tcl : delete a file from the SD card.  openocd -f ap.cfg -c 'set name "x.img"' -f sddel.tcl
init
proc g {a} { return [expr {[c0 read_memory $a 32 1]+0}] }
set b {}; foreach c [split $name ""] { lappend b [scan $c %c] }; lappend b 0
c0 write_memory [expr {0x2007bb18 + 12}] 8 $b
c0 write_memory [expr {0x2007ba64 + 28}] 32 0   ;# forget the last command, or its result is shown as this one's (2026-12-22)
c0 write_memory 0x2007ba5c 32 6
set t0 [clock seconds]
while {[g [expr {0x2007ba64 + 28}]] != 6 && [clock seconds] - $t0 < 10} { sleep 500 }
echo "SD delete $name: done [g [expr {0x2007ba64 + 28}]] result [g [expr {0x2007ba64 + 32}]]"
shutdown
