# bapause.tcl : hold the Mac, copy its screen and the Bad Apple player's place in the film, let it go again.
# The screen is read through the cached address (the uncached one can be a few bytes behind). It goes to ~/vnb/fbp.hex; prints "BAP tick T top Y left B". For bacheck_nb.py on the PC.
init
proc g {a} { return [expr {[c0 read_memory $a 32 1]+0}] }
proc mb {a n} { set v 0; foreach b [c0 read_memory [expr {0x15000000 + $a}] 8 $n] { set v [expr {$v*256 + $b}] }; return $v }
set ok 0
for {set try 0} {$try < 40 && !$ok} {incr try} {
  c0 write_memory 0x2007cb98 8 1
  sleep 60
  set a5 [expr {[g 0x2005973c] & 0xffffff}]
  if {$a5 > 0x1000 && $a5 < 0x7f0000 && [mb [expr {$a5-32}] 4] == 0x4241504c && [mb [expr {$a5-50}] 2] == 0} { set ok 1 } else { c0 write_memory 0x2007cb98 8 0; sleep 37 }
}
if {!$ok} { echo "BAP player not found between frames"; shutdown }
set f [open /home/pi/vnb/fbp.hex w]
for {set a 0x117F1220} {$a < 0x117F1220+60000} {incr a 1000} { puts $f [c0 read_memory $a 32 250] }
close $f
echo "BAP tick [mb [expr {$a5-48}] 2] top [mb [expr {$a5-54}] 2] left [mb [expr {$a5-52}] 2]"
c0 write_memory 0x2007cb98 8 0
shutdown
