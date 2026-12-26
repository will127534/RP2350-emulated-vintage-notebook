"""retag.py <old tag> <new tag> : move the firmware addresses in the Pi helper scripts from one build's symbols to another's."""
import re, sys, os
W = os.path.dirname(os.path.abspath(__file__))
def syms(t):
    A = {}
    for l in open(os.path.join(W, t + '.sym')):
        p = l.split()
        if len(p) == 3 and p[2] not in A: A[p[2]] = p[0].lower()
    return A
a, b = syms(sys.argv[1]), syms(sys.argv[2])
names = ('sd_disks_cmd sd_disks_status sd_disks_xfer ovr_dbg_last_a5 debug_guest_pc guest_paused kbd_bl_target kbd_i2c_send '
         'kbd_i2c_status kbd_dfu_state rtc_sync_status rv3028_lost_power usb_device_request usb_role_now').split()
moved = {n: (a[n], b[n]) for n in names if n in a and n in b and a[n] != b[n]}
for f in 'sd.tcl sdput.py sddel.tcl bastat.tcl gpc.tcl bapause.tcl kb.tcl usbdev.tcl'.split():
    p = os.path.join(W, 'pi', f); s = open(p, newline='').read()
    for i, n in enumerate(names):
        if n in a: s = re.sub('0x' + a[n] + r'\b', '@@%d@@' % i, s, flags=re.I)
    for i, n in enumerate(names):
        if n in b: s = s.replace('@@%d@@' % i, '0x' + b[n])
    open(p, 'w', newline='\n').write(s)
print('moved:', ', '.join(moved) or 'none')
