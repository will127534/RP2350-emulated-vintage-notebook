"""chkdisk.py [folder]: is the disk in the flash the one of the folder (hd.map, hd.dat as mkhd.py wrote them; default ../img), by its map and some sectors?"""
import os, struct, sys
sys.path.append(os.path.dirname(os.path.abspath(__file__)) + '/..')
from probe import rd
SYM = {l.split()[2]: int(l.split()[0], 16) for l in open('pcboot_ram.nm') if len(l.split()) == 3}
IMG = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__)) + '/../img'
m = open(IMG + '/hd.map', 'rb').read(); d = open(IMG + '/hd.dat', 'rb').read()
ok = struct.pack('<4096I', *rd(SYM['hd_map'], 4096)) == m[:16384]
n = len(d) // 512
for i in (0, 5, n // 3, n // 2, n - 1): ok &= struct.pack('<128I', *rd(SYM['hd_data'] + i * 512, 128)) == d[i * 512:i * 512 + 512]
print('disk in the flash:', 'as expected' if ok else 'ANOTHER ONE'); sys.exit(not ok)
