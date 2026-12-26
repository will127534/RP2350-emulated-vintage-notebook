# pcs.tcl : sample both cores' program counters through the debug port without stopping them (set reps N) -> ~/vnb/pcs.txt; pcprof.py / loopprof.py read it
foreach t {c0 c1} { $t write_memory 0xe000edfc 32 [expr {[$t read_memory 0xe000edfc 32 1] | 0x01000000}] }
set n 6000; if {[info exists reps]} { set n $reps }
set f [open /home/pi/vnb/pcs.txt w]
for {set i 0} {$i<$n} {incr i} { puts $f "P [c0 read_memory 0xe000101c 32 1] [c1 read_memory 0xe000101c 32 1]" }
close $f; shutdown
