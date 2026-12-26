# pcwatch.tcl: as fast as the probe reads: time since reset (us), the sound ring's head, where core 0 and core 1 are
init
catch { c0 write_memory 0xe000edfc 32 0x01000000 }
catch { c1 write_memory 0xe000edfc 32 0x01000000 }
set end [expr {[clock milliseconds] + $secs * 1000}]
while {[clock milliseconds] < $end} {
  catch { echo "PW [c0 read_memory 0x400b0028 32 1] [c0 read_memory 0x20047174 32 1] [c0 read_memory 0xe000101c 32 1] [c1 read_memory 0xe000101c 32 1]" }
}
shutdown
