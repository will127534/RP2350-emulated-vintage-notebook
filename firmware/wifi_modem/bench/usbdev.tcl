# usbdev.tcl : the notebook's USB role. -c 'set dev 1' asks for device mode (serial console + the microSD card as a
# drive on port A), -c 'set dev 0' goes back to host. Prints the role and the card hand-over state.
init
proc g {a} { return [expr {[c0 read_memory $a 32 1]+0}] }
if {[info exists dev]} { c0 write_memory 0x2007c700 32 $dev; echo "USB device request <- $dev"; sleep 2500 }
echo "USB request [g 0x2007c700] role [g 0x2007c70c] (1 device, 2 host) | card exported [g [expr {0x2007ba64+156}]] blocks [g [expr {0x2007ba64+160}]] card reads [g [expr {0x2007ba64+164}]] writes [g [expr {0x2007ba64+168}]] errors [g [expr {0x2007ba64+172}]] | kbd i2c present [g 0x2004a578] source [g [expr {0x2004a578+16}]] reports [g [expr {0x2004a578+8}]] bad [g [expr {0x2004a578+12}]]"
shutdown
