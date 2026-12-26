# xip.tcl : cache accesses, hits and misses per Mac instruction, once a second (set reps N). The three RAM addresses are
# global_time_us, umac_speed_x16 (twice) of the 2026-12-21 morning build: replace them from the build's symbols (nm firmware.elf).
proc g {a} { return [expr {[c0 read_memory $a 32 1]+0}] }
echo "QMI m0 timing [format %08x [g 0x400d000c]] rfmt [format %08x [g 0x400d0010]] rcmd [format %08x [g 0x400d0014]]  m1 timing [format %08x [g 0x400d0020]] rfmt [format %08x [g 0x400d0024]] rcmd [format %08x [g 0x400d0028]] wfmt [format %08x [g 0x400d002c]] wcmd [format %08x [g 0x400d0030]] xipctrl [format %08x [g 0x400c8000]]"
set n 5; if {[info exists reps]} { set n $reps }
for {set k 0} {$k < $n} {incr k} {
c0 write_memory 0x400c800c 32 0; c0 write_memory 0x400c8010 32 0
set g0 [g 0x200325c8]; set t0 [g 0x400b0028]; sleep 1000
set hit [g 0x400c800c]; set acc [g 0x400c8010]; set dg [expr {([g 0x200325c8]-$g0)&0xffffffff}]; set dt [expr {([g 0x400b0028]-$t0)&0xffffffff}]; set sp [g 0x200319b4]
set ins [expr {$dg*$sp/16.0/9.0}]
echo "XIP dt $dt us  acc $acc  hit $hit  miss [expr {$acc-$hit}]  mhz [format %.1f [expr {$sp/16.0}]]  instr [format %.0f $ins]  miss/instr [format %.3f [expr {($acc-$hit)/$ins}]]  acc/instr [format %.2f [expr {$acc/$ins}]]  miss/s [format %.0f [expr {($acc-$hit)*1e6/$dt}]]"
}
shutdown
