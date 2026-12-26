"""greystat.py (beside pc.py): `pc.py ram grey ...', the panel's grey levels (panel/grey_panel.inc)
  grey			what is shown and how: mode, load, pictures, time to make one
  grey clear		counters to 0
  grey <pattern> [n]	a test pattern until the next one or `grey off': levels, 16 (the panel's own dither; `16 1': without it), own, text, move, part, onebit
			(first the four bars, then `onebit 1'), match <a> <b> (white shares in per cent round level 1 and level 2)
  grey off		the PC's picture again
  grey scan		when the panel copies its memory to the glass, by ACK and OVSYNC
  grey set <k=v ...>	on=0|1  fast=0|1 (133 ns a byte in the panel's fast mode, 267 without; from the next change of mode on)  wash=0..3|4 (a screen of that level before 1-bit
			pictures return; 4: none)  l1= l2= (how light levels 1 and 2 are, per cent of white)  bend=0..16  gain=16..32, 0 by itself  dither=2|4  modes=1..15
  grey shot <x.pgm>	the grey picture as the driver sends it, turned back"""
import struct, sys, time
PAT = {'levels': 1, '16': 2, 'own': 3, 'text': 4, 'move': 5, 'part': 6, 'onebit': 7, 'scan': 8, 'match': 9}
F = 'mode bytes load_us load_max loads loads_1bit shown turns late conv_us conv_max conv_sum to_grey to_1bit switch_us forced pattern scan_n scan_period scan_down scan_up scan_pulse ack_busy'.split()
G = 'set1 set2 touched pictures bands gain bright w h mode palettes'.split()
def get(SYM, rd):
    s = dict(zip(F, rd(SYM['grey_stat'], len(F)))); s['set'] = rd(SYM['grey_set'], 3); s['g'] = dict(zip(G, rd(SYM['vnbgrey'], len(G)))); s['t'] = rd(0x400b0028, 1)[0]; return s
def line(SYM, rd, sec=2):
    a = get(SYM, rd); time.sleep(sec); b = get(SYM, rd); dt = ((b['t'] - a['t']) & 0xffffffff) / 1e6; d = lambda k: (b[k] - a[k]) / dt; g = b['g']
    m = ['1 bit a dot', 'going to grey', 'GREY, 2 bits a dot', 'going back to 1 bit', 'TEST PATTERN %d' % b['pattern']][b['mode']]
    print('panel mode: %s; a load of %d bytes takes %.2f ms (longest %.2f); loads %.1f/s in 1 bit, %.1f/s in grey or a pattern' % (m, b['bytes'], b['load_us'] / 1e3, b['load_max'] / 1e3, d('loads_1bit'), d('loads')))
    print('grey pictures: %d shown, %.1f a second (looked for one %.1f times a second), %d put off because a load was under way; making one %.2f ms, mean %.2f, longest %.2f; core 0 busy with it %.1f %%' % (
        b['shown'], d('shown'), d('turns'), b['late'], b['conv_us'] / 1e3, b['conv_sum'] / 1e3 / b['shown'] if b['shown'] else 0, b['conv_max'] / 1e3, (b['conv_sum'] - a['conv_sum']) / dt / 1e4))
    print('last picture %d x %d, %s; gain %d/16%s, bright end %d of 255; %d colour tables, %d strips' % (g['w'], g['h'], {4: '256 colours', 3: 'CGA', 2: '16 colours'}.get(g['mode'], '-'), g['gain'], '' if g['set1'] >> 24 else ' (by itself)', g['bright'], g['palettes'], g['bands']))
    print('switched to grey %d, back %d times, the last in %.1f ms; ACK found busy before one %d times, forced %d' % (b['to_grey'], b['to_1bit'], b['switch_us'] / 1e3, b['ack_busy'], b['forced']))
    lv = struct.pack('<I', g['set2']); s1 = struct.pack('<I', g['set1'])
    print('set: on=%d fast=%d wash=%d l1=%d l2=%d bend=%d gain=%d dither=%d modes=%d' % (not b['set'][0], b['set'][1], b['set'][2], round(lv[1] / 2.55), round(lv[2] / 2.55), s1[2], s1[3], s1[1], s1[0]))
def cmd(SYM, rd, wr, n, arg=0):
    wr(SYM['grey_cmd'] + 4, [n, arg]); wr(SYM['grey_cmd'], [1]); time.sleep(1.2)
    if rd(SYM['grey_cmd'], 1)[0]: sys.exit('not taken: is the PC running (go), and the panel not held (hold 0)?')
def show(SYM, rd, wr, a):
    if 'grey_stat' not in SYM: sys.exit('this firmware has no grey (GREY=0)')
    if not a: line(SYM, rd)
    elif a[0] == 'clear':
        for k in 'load_max shown turns late conv_max conv_sum loads loads_1bit ack_busy forced'.split(): wr(SYM['grey_stat'] + 4 * F.index(k), [0])
    elif a[0] == 'off': cmd(SYM, rd, wr, 0)
    elif a[0] == 'scan':
        cmd(SYM, rd, wr, 8); s = get(SYM, rd); print('%(scan_n)d pulses, one every %(scan_period)d us, %(scan_pulse)d us long; ACK low (copying) from %(scan_down)d to %(scan_up)d us after the pulse (0 and 0: ACK did not move)' % s)
    elif a[0] in PAT:
        n = [int(x) for x in a[1:]]
        cmd(SYM, rd, wr, PAT[a[0]], round(n[0] * 2.55) | round(n[1] * 2.55) << 8 if a[0] == 'match' else n[0] if n else 0)
    elif a[0] == 'set':
        k = {x: int(y) for x, y in (z.split('=') for z in a[1:])}; s = rd(SYM['grey_set'], 3); b = bytearray(struct.pack('<2I', *rd(SYM['vnbgrey'], 2)))
        for x, y in k.items():
            if x == 'on': s[0] = 1 - y
            elif x == 'fast': s[1] = y
            elif x == 'wash': s[2] = y
            else: i = dict(modes=0, dither=1, bend=2, gain=3, l1=5, l2=6)[x]; b[i] = round(y * 2.55) if i > 4 else y
        wr(SYM['grey_set'], s); wr(SYM['vnbgrey'], list(struct.unpack('<2I', b)) + [1])
    elif a[0] == 'shot':
        p, q = (struct.pack('<15000I', *rd(SYM[n], 15000)) for n in ('lcd_stage_a', 'frame')); b = p + q; o = bytearray(480000)
        for x in range(800):
            for i in range(150):
                c = b[x * 150 + i]
                for k in range(4): o[(599 - 4 * i - k) * 800 + x] = (c >> (6 - 2 * k) & 3) * 85
        open(a[1], 'wb').write(b'P5\n800 600\n255\n' + bytes(o))
    else: sys.exit(__doc__)
