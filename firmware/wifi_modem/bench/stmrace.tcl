# stmrace.tcl : catch the keyboard's STM32 over SWD in the moment after a reset, before QMK turns its SWD pins into
# matrix columns, and halt it there. Something else must be resetting the keyboard meanwhile (kb reset loop).
catch {init}
set got 0
for {set i 0} {$i < 3000 && !$got} {incr i} {
  if {[catch {dap init}]} continue
  if {[catch {stm32f0x.cpu arp_examine}]} continue
  if {[catch {stm32f0x.cpu arp_halt}]} continue
  if {[catch {stm32f0x.cpu arp_waitstate halted 50}]} continue
  set got 1
}
if {!$got} { echo "RACE lost after $i tries"; shutdown }
echo "RACE halted after $i tries: pc [reg pc]"
set f [open /home/pi/vnb/race.flag w]; puts $f halted; close $f
if {[info exists doflash]} {
  flash write_image erase /home/pi/vnb/qmk/.build/solderparty_keebdeck_basic_vnb.bin 0x08000000
  echo "RACE verify: [verify_image /home/pi/vnb/qmk/.build/solderparty_keebdeck_basic_vnb.bin 0x08000000]"
  reset run
  echo "RACE flashed and restarted"
}
shutdown
