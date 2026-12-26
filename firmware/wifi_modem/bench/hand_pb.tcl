# mouse on the notebook over SWD: mv x y, click, dbl
proc cur {} { set v [c0 read_memory 0x15000828 8 4]; return [list [expr {([lindex $v 2]<<8)|[lindex $v 3]}] [expr {([lindex $v 0]<<8)|[lindex $v 1]}]] }
proc mv {x y} { for {set i 0} {$i<400} {incr i} { lassign [cur] cx cy; set dx [expr {$x-$cx}]; set dy [expr {$y-$cy}]; if {$dx==0 && $dy==0} break
  # the PowerBook's system speeds large movements up (10 counts move 20 dots, 30 move 120): far away in tens, near in ones
  foreach v {dx dy} { set d [set $v]; set a [expr {abs($d)}]; set s [expr {$d<0?-1:1}]; set $v [expr {$a>=40 ? 10*$s : ($a>=8 ? 3*$s : ($a ? $s : 0))}] }
  c0 write_memory 0x20058e9c 32 [list [expr {$dx & 0xffffffff}] [expr {$dy & 0xffffffff}]]; sleep 45 }; return [cur] }
proc btn {b} { c0 write_memory 0x20058e84 32 $b; sleep 80 }
proc click {} { btn 1; btn 0 }
proc dbl {} { btn 1; btn 0; btn 1; btn 0 }
