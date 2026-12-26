#!/usr/bin/env python3
"""ovl.py <flash|ram|hot> <image in the flash> <changed image> (beside pc.py): the sectors that differ go into the firmware's place for written sectors
(PSRAM), through the probe. After `pc.py ram go keep=1 ...' the PC starts from the changed disk; a power-off forgets it. Nothing is flashed."""
import os, struct, sys
b, c = (open(f, 'rb').read() for f in sys.argv[2:4]); os.chdir(os.path.dirname(os.path.abspath(__file__)))
sys.path.append(os.path.dirname(os.path.abspath(__file__)) + '/..')
from probe import rd, wr
SYM = {l.split()[2]: int(l.split()[0], 16) for l in open('pcboot_%s.nm' % sys.argv[1]) if len(l.split()) == 3}
TAB, DATA, N = 0x11880000, 0x11900000, 16384
assert len(b) == len(c)
d = [i for i in range(len(b) // 512) if b[i * 512:i * 512 + 512] != c[i * 512:i * 512 + 512]]
n = rd(SYM['next_ovl'], 1)[0]; t = rd(TAB, N); new = []; assert n + len(d) < 14336
if n: print('(%d sectors were written before)' % n)
wr(DATA + n * 512, struct.unpack('<%dI' % (128 * len(d)), b''.join(c[i * 512:i * 512 + 512] for i in d)))
lines = []
for k, lba in enumerate(d):
    i = (lba * 2654435761 & 0xffffffff) >> 18
    while t[i] and t[i] != lba + 1: i = (i + 1) % N
    t[i] = lba + 1; lines += ['c0 write_memory 0x%x 32 {0x%x}' % (TAB + 4 * (N + i), n + k), 'c0 write_memory 0x%x 32 {0x%x}' % (TAB + 4 * i, lba + 1)]
open('ovl.tcl', 'w').write('\n'.join(lines) + '\n')
from probe import ocd
if 'WRITTEN' not in ocd(['source ovl.tcl', 'echo WRITTEN']): sys.exit('not written')
wr(SYM['next_ovl'], [n + len(d)]); print(len(d), 'sectors')
