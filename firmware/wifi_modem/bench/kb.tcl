# kb.tcl : keyboard over I2C, keyboard loader and clock status (addresses of one firmware build).
#   -c 'set blt N'  writes the backlight target first (14 = send the keyboard into its bootloader over USB)
#   -c 'set send B' has the notebook write byte B to the keyboard over I2C
init
proc g {a} { return [expr {[c0 read_memory $a 32 1]+0}] }
if {[info exists blt]} { c0 write_memory 0x2003e4cc 32 $blt; echo "KB backlight target <- $blt" }
if {[info exists send]} { c0 write_memory 0x2004a574 32 [expr {0x100 | $send}]; echo "KB i2c send <- $send" }
echo "KB i2c present [g 0x2004a578] polls [g [expr {0x2004a578+4}]] reports [g [expr {0x2004a578+8}]] bad [g [expr {0x2004a578+12}]] source [g [expr {0x2004a578+16}]] last [c0 read_memory [expr {0x2004a578+20}] 8 10] | usb-loader state [g 0x2004a524] | bl target [g 0x2003e4cc]"
set tb [c0 read_memory 0x1100020c 8 4]
set mt [expr {([lindex $tb 0]<<24)|([lindex $tb 1]<<16)|([lindex $tb 2]<<8)|[lindex $tb 3]}]
echo "CLK from_chip [g 0x200799f0] boot_seconds [format 0x%x [g [expr {0x200799f0+4}]]] chip_sets [g [expr {0x200799f0+8}]] fails [g [expr {0x200799f0+12}]] lost_power [g 0x20079a10] | Mac Time [format 0x%x $mt] = [clock format [expr {$mt - 2082844800}] -format {%Y-%m-%d %H:%M:%S} -gmt 1]"
shutdown
