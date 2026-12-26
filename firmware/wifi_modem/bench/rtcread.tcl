# rtcread.tcl : read the RV-3028 (I2C0 0x52) through the RP2350's I2C0 block over SWD, twice, 3 s apart.
# Uses the bus between the firmware's own transfers (trackpad untouched): a debug read, not a driver.
init
set B 0x40090000
proc w {o v} { global B; c0 write_memory [expr {$B+$o}] 32 $v }
proc r {o} { global B; return [expr {[c0 read_memory [expr {$B+$o}] 32 1]+0}] }
proc rdreg {reg n} {
  set oldtar [r 0x04]
  w 0x6c 0; w 0x04 0x52; w 0x6c 1
  w 0x10 $reg
  for {set i 0} {$i < $n} {incr i} { set c 0x100; if {$i == 0} { set c [expr {$c | 0x400}] }; if {$i == $n-1} { set c [expr {$c | 0x200}] }; w 0x10 $c }
  sleep 30
  set out {}
  if {[r 0x34] & 0x40} { set src [r 0x80]; r 0x54; set out [list abort [format 0x%x $src]] } else { while {[r 0x78] > 0} { lappend out [format %02x [expr {[r 0x10] & 0xff}]] } }
  w 0x6c 0; w 0x04 $oldtar; w 0x6c 1
  return $out
}
echo "RTC time  [rdreg 0x00 7]   (sec min hour weekday date month year, BCD)"
echo "RTC status [rdreg 0x0e 1]  eebackup [rdreg 0x37 1]"
sleep 3000
echo "RTC time  [rdreg 0x00 7]   3 s later"
shutdown
