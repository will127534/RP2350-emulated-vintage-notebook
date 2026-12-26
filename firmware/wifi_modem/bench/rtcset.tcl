# rtcset.tcl : set the RV-3028 to the Pi's clock (local time) through the RP2350's I2C0 block over SWD. Read it back with rtcread.tcl.
init
set B 0x40090000
proc w {o v} { global B; c0 write_memory [expr {$B+$o}] 32 $v }
proc r {o} { global B; return [expr {[c0 read_memory [expr {$B+$o}] 32 1]+0}] }
proc bcd {v} { return [expr {($v/10)*16 + $v%10}] }
set oldtar [r 0x04]
w 0x6c 0; w 0x04 0x52; w 0x6c 1
set t [clock seconds]
scan [clock format $t -format "%S %M %H %u %d %m %y"] "%d %d %d %d %d %d %d" s mi h wd d mo y
w 0x10 0x00
set vals [list [bcd $s] [bcd $mi] [bcd $h] [expr {$wd % 7}] [bcd $d] [bcd $mo] [bcd $y]]
set i 0
foreach v $vals { incr i; if {$i == 7} { set v [expr {$v | 0x200}] }; w 0x10 $v }
sleep 30
if {[r 0x34] & 0x40} { echo "RTC set aborted [format 0x%x [r 0x80]]"; r 0x54 } else { echo "RTC set to [clock format $t -format {%Y-%m-%d %H:%M:%S}]" }
w 0x6c 0; w 0x04 $oldtar; w 0x6c 1
shutdown
