# sd.tcl : SD disk status; "set cmd N" first to run a test command (sd_disks.c SD_CMD_*) and wait for it
proc g {a} { return [expr {[c0 read_memory $a 32 1]+0}] }
proc show {} {
  set w [c0 read_memory 0x2007ba64 32 18]
  set names {}
  foreach off {72 112} { set b [c0 read_memory [expr {0x2007ba64 + $off}] 8 40]; set s ""; foreach c $b { if {$c == 0} break; append s [format %c $c] }; lappend names $s }
  echo "SD state [lindex $w 0] card [expr {[lindex $w 1]+0}] mount [expr {[lindex $w 2]+0}] images [expr {[lindex $w 3]+0}] reads [expr {[lindex $w 4]+0}] writes [expr {[lindex $w 5]+0}] errors [expr {[lindex $w 6]+0}] cmd_done [expr {[lindex $w 7]+0}] cmd_result [expr {[lindex $w 8]+0}] progress_kb [expr {[lindex $w 9]+0}] sizes [expr {[lindex $w 10]/1024}]K [expr {[lindex $w 11]/1024}]K offsets [expr {[lindex $w 12]+0}] [expr {[lindex $w 13]+0}] kinds [expr {[lindex $w 14]+0}] [expr {[lindex $w 15]+0}] ro [expr {[lindex $w 16]+0}] [expr {[lindex $w 17]+0}] names $names"
}
if {[info exists cmd]} {
  c0 write_memory [expr {0x2007ba64 + 28}] 32 0
  c0 write_memory 0x2007ba5c 32 $cmd
  set t0 [clock seconds]
  while {[g [expr {0x2007ba64 + 28}]] != $cmd && [clock seconds] - $t0 < $wait} { sleep 1000 }
  echo "SD command $cmd: done [g [expr {0x2007ba64 + 28}]] result [g [expr {0x2007ba64 + 32}]] after [expr {[clock seconds]-$t0}] s"
}
show
shutdown
