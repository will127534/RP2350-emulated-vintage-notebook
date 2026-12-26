# bastat.tcl : Bad Apple player timing on the notebook (8 MB build: Mac RAM at 0x15000000 uncached). set secs N first for the window.
init
proc g {a} { return [expr {[c0 read_memory $a 32 1]+0}] }
proc mb {a n} { set v 0; foreach b [c0 read_memory [expr {0x15000000 + $a}] 8 $n] { set v [expr {$v*256 + $b}] }; return $v }
proc snap {} {
  for {set i 0} {$i < 200} {incr i} {
    set a5 [expr {[g 0x2005973c] & 0xffffff}]
    if {$a5 > 0x1000 && $a5 < 0x7f0000 && [mb [expr {$a5-32}] 4] == 0x4241504c} {
      set wp [expr {[mb [expr {$a5-92}] 4] & 0xffffff}]; set d [expr {$wp + 25600 + 32}]
      return [list [mb [expr {$a5-48}] 2] [mb [expr {$d+4}] 4] [mb [expr {$d+8}] 2] [mb [expr {$d+10}] 4] [mb [expr {$d+14}] 4] [mb [expr {$a5-26}] 2] [mb [expr {$a5-24}] 2] [mb [expr {$a5-20}] 2] [g 0x400b0028] [mb [expr {$wp + 46176 + 38}] 4] [mb [expr {$wp + 46176 + 36}] 2]]
    }
  }
  return {}
}
if {![info exists secs]} { set secs 10 }
set a [snap]; if {$a == {}} { echo "BA player not found"; shutdown }
sleep [expr {$secs*1000}]
set b [snap]; if {$b == {}} { echo "BA player gone"; shutdown }
set dt [expr {(([lindex $b 8]-[lindex $a 8]) & 0xffffffff)/1e6}]
echo "BA [lindex $b 5]x[lindex $b 6] frame_ticks [lindex $b 7] tick [lindex $b 0] : [format %.1f [expr {([lindex $b 3]-[lindex $a 3])/$dt}]] ticks/s, [format %.1f [expr {([lindex $b 4]-[lindex $a 4])/$dt}]] pictures/s, overruns +[expr {[lindex $b 1]-[lindex $a 1]}] (total [lindex $b 1]), worst stretch [lindex $b 2] ticks, over [format %.1f $dt] s | sound queue: ran dry +[expr {[lindex $b 9]-[lindex $a 9]}] (total [lindex $b 9]), holds [lindex $b 10] of 6"
shutdown
