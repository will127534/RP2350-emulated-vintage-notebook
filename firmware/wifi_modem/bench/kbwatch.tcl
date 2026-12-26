# kbwatch.tcl : watch the keyboard's I2C reports for "secs" seconds (default 60) and print each new one.
init
proc g {a} { return [expr {[c0 read_memory $a 32 1]+0}] }
if {![info exists secs]} { set secs 60 }
set r0 [g [expr {0x2004a43c+8}]]; set q0 [g 0x2004a4a4]; set lastc -1; set keys {}
set t0 [clock seconds]
while {[clock seconds] - $t0 < $secs} {
  set b [c0 read_memory [expr {0x2004a43c+20}] 8 10]
  set c [lindex $b 0]
  if {$c != $lastc} {
    set lastc $c
    foreach k [lrange $b 3 8] { if {$k != 0 && [lsearch $keys $k] < 0} { lappend keys $k } }
    if {[lindex $b 2] != 0} { if {[lsearch $keys mod[lindex $b 2]] < 0} { lappend keys mod[lindex $b 2] } }
  }
  sleep 15
}
echo "KW reports +[expr {[g [expr {0x2004a43c+8}]]-$r0}] bad [g [expr {0x2004a43c+12}]] source [g [expr {0x2004a43c+16}]] Mac key events +[expr {[g 0x2004a4a4]-$q0}] key codes seen: $keys"
shutdown
