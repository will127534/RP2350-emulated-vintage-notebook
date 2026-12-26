# ringwatch.tcl: as fast as the probe reads: time since reset (us), the sound ring's head and tail, the ran-dry counter
init
set end [expr {[clock milliseconds] + $secs * 1000}]
while {[clock milliseconds] < $end} {
  catch { echo "RW [c0 read_memory 0x400b0028 32 1] [c0 read_memory 0x20047170 32 3]" }
}
shutdown
