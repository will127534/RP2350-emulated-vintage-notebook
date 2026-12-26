"""grow.py <24 MB image> <out.img> <folder of fat16.py> [sectors a cluster]: the disk pcdisk.c makes on the card, by another way: a new 64 MB FAT16 with larger clusters
(DOS walks the whole FAT to count the free ones). Root files first, then folder after folder, each file in
one piece, folder entries as they are except for the first cluster. hosttest.c compares pcdisk.c's result with it byte for byte."""
import struct, sys
sys.path.insert(0, sys.argv[3])
import fat16
S = 512; TOT = 131040; START = 63; SPC = int(sys.argv[4]) if len(sys.argv) > 4 else 16
o = fat16.Fat(sys.argv[1])
ps = TOT - START; n = (ps - 1 - 32) // SPC; spf = (n + 2) * 2 // S + 1
fat0 = START + 1; root = fat0 + 2 * spf; data = root + 32
img = bytearray(TOT * S); fat = [0xfff8, 0xffff] + [0] * (spf * 256 - 2); nxt = 2
def place(c, zero_tail):
    """old chain from cluster c -> new first cluster, and the bytes"""
    global nxt
    k = o.chain(c); d = b''.join(o.rd(o.ds + (x - 2) * o.spc, o.spc) for x in k); m = (len(d) // S + SPC - 1) // SPC; f = nxt
    for i in range(m): fat[f + i] = f + i + 1 if i < m - 1 else 0xffff
    nxt += m
    return f, bytearray(d)
def put(f, d): a = (data + (f - 2) * SPC) * S; img[a:a + len(d)] = d
def entries(d, me, up):
    """gives every entry of a folder its new first cluster; folders after all files"""
    later = []
    for i in range(0, len(d), 32):
        e = d[i:i + 32]
        if e[0] == 0: break
        if e[0] == 0xe5 or e[11] & 8: continue
        c = struct.unpack_from('<H', e, 26)[0]
        if e[0] == 0x2e: v = me if e[1] != 0x2e else up
        elif c < 2: continue
        elif e[11] & 16: later.append((i, c)); continue
        else: v, b = place(c, 0); put(v, b)
        struct.pack_into('<H', d, i + 26, v)
    for i, c in later:
        v, b = place(c, 1); struct.pack_into('<H', d, i + 26, v); entries(b, v, me); put(v, b)
r = bytearray(o.rd(o.rs, 32)); entries(r, 0, 0); img[root * S:root * S + len(r)] = r
f = struct.pack('<%dH' % len(fat), *fat)
for i in (0, 1): img[(fat0 + i * spf) * S:(fat0 + i * spf) * S + len(f)] = f
img[:START * S] = o.rd(0, START); b = bytearray(o.rd(START))
img[446 + 4] = 6; img[446 + 5:446 + 8] = fat16.chs(TOT - 1); struct.pack_into('<I', img, 446 + 12, ps)
b[13] = SPC; struct.pack_into('<H', b, 19, 0); struct.pack_into('<H', b, 22, spf); struct.pack_into('<I', b, 32, ps)
img[START * S:(START + 1) * S] = b
open(sys.argv[2], 'wb').write(img); print('clusters of %d sectors: %d, used %d' % (SPC, n, nxt - 2))
