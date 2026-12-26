# prof.tcl : every 100 ms for $dur s: ms, bytes to the Mac, bytes from the Mac, receive ring depth, XOFFs from the Mac, emulated MHz x16
proc g {a} { return [expr {[c0 read_memory $a 32 1]+0}] }
set t0 [g 0x400b0028]; set f [open /tmp/prof.txt w]
while {1} { set t [expr {(([g 0x400b0028]-$t0)&0xffffffff)/1000}]; if {$t > $dur*1000} break
  puts $f "$t [g 0x2006f5d8] [g 0x2006f98c] [expr {([g 0x2006ea00]-[g 0x2006ea04])&0xffffffff}] [g [expr {0x2006f994+4}]] [g 0x200319b0]"; sleep 90 }
close $f; shutdown
