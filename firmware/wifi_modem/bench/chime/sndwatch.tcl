# sndwatch.tcl: for `secs` seconds, 6 times a second: time since reset, the Mac firmware's sound buffer (256 frames): lowest and highest sample
init
set end [expr {[clock milliseconds] + $secs * 1000}]
while {[clock milliseconds] < $end} {
  if {[catch {
    set t [expr {[c0 read_memory 0x400b0028 32 1] / 1000}]
    set w [c0 read_memory 0x20042128 32 256]
    set lo 99999; set hi -99999
    foreach x $w { set s [expr {($x >> 16) & 0xffff}]; if {$s > 32767} { set s [expr {$s - 65536}] }; if {$s < $lo} { set lo $s }; if {$s > $hi} { set hi $s } }
    echo "SW $t ms lo $lo hi $hi [format %08x [lindex $w 0]] [format %08x [lindex $w 2]]"
  }]} { echo "SW (no answer)" }
  sleep 120
}
shutdown
