#!/usr/bin/env python3
"""pokefile.py <nm name> <hd.img> <dir> <file> (beside pc.py): puts a small file onto the running PC's disk without flashing: into the
firmware's PSRAM overlay, where the guest's own writes go. The directory must be one DOS has not read since the start; gone at the next start."""
import os, shutil, struct, subprocess, sys
sys.path.append(os.path.dirname(os.path.abspath(__file__)) + '/../..')
from probe import rd, wr
SYM = {l.split()[2]: int(l.split()[0], 16) for l in open('pcboot_%s.nm' % sys.argv[1]) if len(l.split()) == 3}
img, d, f = sys.argv[2:5]
shutil.copy(img, 'poke.img')
subprocess.run([sys.executable, os.path.dirname(os.path.abspath(__file__)) + '/../../../ref/fat16.py', 'put', 'poke.img', d, f], check=True)
a, b = open(img, 'rb').read(), open('poke.img', 'rb').read(); os.remove('poke.img')
TAB, DATA, N = 0x11880000, 0x11900000, 16384		# as OVL_ in pcboot.c
k = rd(SYM['next_ovl'], 1)[0]
for l in range(len(b) // 512):
    s = b[l * 512:l * 512 + 512]
    if s == a[l * 512:l * 512 + 512]: continue
    i = (l * 2654435761 & 0xffffffff) >> 18
    while True:
        t = rd(TAB + 4 * i, 1)[0]
        if t in (0, l + 1): break
        i = (i + 1) & (N - 1)
    n = rd(TAB + 4 * (N + i), 1)[0] if t else k
    wr(DATA + 512 * n, struct.unpack('<128I', s)); wr(TAB + 4 * (N + i), [n]); 
    if not t: k += 1; wr(SYM['next_ovl'], [k]); wr(TAB + 4 * i, [l + 1])
    print('sector', l, 'in place', n)
