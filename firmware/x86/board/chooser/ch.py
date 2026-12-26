#!/usr/bin/env python3
"""ch.py: the chooser through the debug probe, nothing halted (dual.h).
  stat            what the chooser did at the last start, and the address translation (which machine runs)
  into mac|pc|menu [keep]   what a firmware's dual_restart() does, done from the probe: request in the scratch registers, watchdog reset
  key <enter|up|down|m|p>       in the menu, as if pressed      shot <x.pbm>   the menu as the panel driver sends it   (both need chooser.nm)"""
import os, sys, time
os.chdir(os.path.dirname(os.path.abspath(__file__)))
sys.path.append(os.path.dirname(os.path.abspath(__file__)) + '/..')
from probe import rd, wr, ocd
WD, POW, QMI, MAGIC = 0x400d8000, 0x40100000, 0x400d0000, 0x3b86c0a5
def stat():
    p = rd(POW + 0xb0, 8); t = rd(QMI + 0x34, 4); w = rd(WD + 0x08, 5); up = rd(0x400b0028, 1)[0]
    why = {1: 'as last time (older choosers)', 2: 'key held', 3: 'menu', 4: 'menu, nobody chose', 5: 'asked for by a running machine'}
    print('up %.2f s; starts since power-on %d; chip_reset %08x; watchdog reason %d, scratch 0-3 %s' % (up / 1e6, p[0], rd(POW + 0x2c, 1)[0], w[0], ' '.join('%08x' % x for x in w[1:])))
    k = p[5]
    print('chooser: looked at the keys %d times; keyboard answered after %s ms, whole look %d ms; first key %02xh, modifiers %02xh; %s -> %s; lost request %08x' % (
        p[6], p[4] >> 16 if p[4] >> 16 != 0xffff else 'NO', p[4] & 0xffff, k & 255, k >> 8 & 255, why.get(k >> 16 & 255, '-'), 'PC' if k >> 24 & 1 else 'Mac', p[7]))
    print('address translation %s: %s' % (' '.join('%08x' % x for x in t), 'none' if t == [0x04000000, 0x04000400, 0x04000800, 0x04000c00] else 'set by the chooser'))
def into(m, keep):
    r = m | (0x100 if keep else 0)
    ocd(['c0 write_memory 0x%x 32 {0x%x 0x%x}' % (WD + 0x14, r, r ^ MAGIC), 'c0 write_memory 0x%x 32 0' % (WD + 0x1c),
         'c0 write_memory 0x40018008 32 0x01fffff3', 'c0 write_memory 0x%x 32 0x80000000' % (WD + 0x2000)])
if sys.argv[1] == 'stat': stat()
elif sys.argv[1] == 'into': into({'mac': 0, 'pc': 1, 'menu': 0x200}[sys.argv[2]], 'keep' in sys.argv)
else:
    S = {l.split()[2]: int(l.split()[0], 16) for l in open('chooser.nm') if len(l.split()) == 3}
    if sys.argv[1] == 'key': wr(S['menu_test_key'], [dict(enter=0x28, up=0x52, down=0x51, m=0x10, p=0x13)[sys.argv[2]]])
    elif sys.argv[1] == 'shot':
        import struct
        b = struct.pack('<15000I', *rd(S['lcd_stage_a'], 15000)); o = bytearray(60000)
        for x in range(800):			# as pc.py unturn()
            for g in range(75):
                c = b[x * 75 + g] ^ 255
                for k in range(8):
                    if c >> (7 - k) & 1: o[(599 - g * 8 - k) * 100 + (x >> 3)] |= 128 >> (x & 7)
        open(sys.argv[2], 'wb').write(b'P4\n800 600\n' + bytes(o))
        v = [rd(S[n], 1)[0] for n in ('debug_video_init_stage', 'debug_lcd_frames_sent', 'debug_lcd_movie')]
        print('panel: init stage %d (12 = done), pictures sent %d, mode %d' % tuple(v))
