#!/usr/bin/env python3
"""wintest.py <folder> <image with install.py's work> <3|s>: NOTEBOOK from its icon in Program Manager, in enhanced mode in a window and full screen, in standard mode; pictures in <folder>."""
import os, shutil, sys
import session as S
def main(out, src, mode):
    e = S.Esp(); img = out + '/w.img'; shutil.copy(src, img); os.chmod(img, 0o644); pc = S.start(img); g = pc.go
    pc.until(60, 'Windows 3.1'); g("'3", 'enter'); pc.until(60, 'C:\\>'); g("'win /" + mode, 'enter', 9)
    g('=w0_pm', 'alt-w', 'esc', 'esc'); g('left', 'down', 1, '=w0b_icon', 'enter', 5, '=w1_start')
    e('nets 20'); g("'w", 5, '=w2_networks', 'down', 'down', 'enter', 1.5, "'" + S.PW, 1, '=w3_password'); g('enter', 1.5, '=w4_joining', 4, '=w5_joined', 'sp', 1)
    e('mice 3'); g("'p", 8, '=w6_mice', 'down', 'enter', 1, '=w7_pairing', 4, '=w8_paired', 'sp', 1)
    print(e('show'))
    if mode == '3': g('alt-enter', 3, '=w9_full', 'alt-enter', 3, '=wa_window')
    e('dead 1'); g(8, '=wb_dead'); e('dead 0'); g(3, "'q", 3, '=wc_left')
    pc.do('save ' + out + '/mem.bin'); m = open(out + '/mem.bin', 'rb').read(); os.remove(out + '/mem.bin'); print('copies of the password in memory:', m.count(S.PW.encode()))
    print(pc.do('log')); pc.off(); e.p.kill(); os.remove(img); print('DONE')
main(S.OUT, *sys.argv[2:4])
