# wl.tcl : the notebook's copy of the modem's Wi-Fi state (struct wifi_link_state) and link counters
source [find ap.cfg]
init
proc rd {a n} { return [read_memory $a 8 $n] }
proc w32 {a} { return [lindex [read_memory $a 32 1] 0] }
set S $::env(WL_STATE)
set b [rd $S 48]
echo "status_seq [w32 $S] status [lindex $b 4] rssi [lindex $b 5] ip [lrange $b 6 9] ssid_len [lindex $b 10] scanning [lindex $b 43] scan_count [lindex $b 44]"
set s ""
foreach c [lrange $b 11 [expr {10 + [lindex $b 10]}]] { append s [format %c $c] }
echo "ssid '$s'"
foreach {n a} $::env(WL_VARS) { echo "$n [w32 $a]" }
shutdown
