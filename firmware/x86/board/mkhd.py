"""mkhd.py <disk image> <out folder>: hd.map and hd.dat, the sectors that are not all zero (pcboot.c reads them from flash)"""
import struct, sys
d = open(sys.argv[1], 'rb').read()
n = [i for i in range(len(d) // 512) if any(d[i * 512:i * 512 + 512])]
open(sys.argv[2] + '/hd.map', 'wb').write(struct.pack('<II%dI' % len(n), len(d) // 512, len(n), *n))
open(sys.argv[2] + '/hd.dat', 'wb').write(b''.join(d[i * 512:i * 512 + 512] for i in n))
print(len(n), 'of', len(d) // 512, 'sectors kept')
