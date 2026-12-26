"""mkstick.py <img> <MB> <12|16|32> [file ...]: an image as a USB stick comes from the shop: partition table with 255 heads x 63 sectors (CHS as Windows writes
it), one FAT partition from sector 2048 on, files in the root. A sparse file: only what is written takes room. "none" instead of the type: no partition table."""
import os, struct, sys
img, mb, ty = sys.argv[1], int(sys.argv[2]), sys.argv[3]
super_ = ty == 'none'; fat = 16 if super_ else int(ty)
N = mb * 2048; ST = 0 if super_ else 2048; L = N - ST
spc = {12: 16, 16: 64 if mb > 1024 else 32 if mb > 512 else 16 if mb > 256 else 8, 32: 8 if mb <= 8192 else 16 if mb <= 16384 else 32}[fat]
res = 32 if fat == 32 else 8; nr = 0 if fat == 32 else 512
bits = fat; spf = 1
while True:
    n = (L - res - 2 * spf - nr // 16) // spc
    need = ((n + 2) * bits // 8 + 511) // 512
    if need <= spf: break
    spf = need
print('FAT%d, %d clusters of %d sectors, FAT %d sectors' % (fat, n, spc, spf))
def chs(l):
    c, h, s = l // (255 * 63), l // 63 % 255, l % 63 + 1
    return bytes([254, 255, 255]) if c > 1023 else bytes([h, s | (c >> 8) << 6, c & 255])
f = open(img, 'wb'); f.truncate(N * 512)
def wr(l, d): f.seek(l * 512); f.write(d)
bpb = struct.pack('<3s8sHBHBHHBHHHII', b'\xeb\x58\x90', b'MSDOS5.0', 512, spc, res, 2, nr, L if L < 65536 else 0, 0xf8, 0 if fat == 32 else spf, 63, 255, ST, 0 if L < 65536 else L)
if fat == 32: bpb += struct.pack('<IHHIHH12sBBBI11s8s', spf, 0, 0, 2, 1, 6, b'', 0x80, 0, 0x29, 0x12345678, b'USBSTICK   ', b'FAT32   ')
else: bpb += struct.pack('<BBBI11s8s', 0x80, 0, 0x29, 0x12345678, b'USBSTICK   ', b'FAT%d   ' % fat)
bs = bytearray(bpb.ljust(510, b'\0') + b'\x55\xaa')
wr(ST, bs)
if fat == 32: wr(ST + 6, bs); fi = bytearray(512); fi[0:4] = b'RRaA'; fi[484:488] = b'rrAa'; fi[488:496] = b'\xff' * 8; fi[510:] = b'\x55\xaa'; wr(ST + 1, fi); wr(ST + 7, fi)
if not super_:
    t = 0x0c if fat == 32 else 0x0e if N > 1023 * 255 * 63 else 6 if L >= 65536 else 4 if fat == 16 else 1
    m = bytearray(512); m[446:462] = bytes([0x80]) + chs(ST) + bytes([t]) + chs(N - 1) + struct.pack('<II', ST, L); m[440:444] = b'VNBU'; m[510:] = b'\x55\xaa'; wr(0, m)
F0 = ST + res; root = F0 + 2 * spf; data = root + nr // 16
F = [0x0ffffff8, 0x0fffffff] + ([0x0fffffff] if fat == 32 else []); D = [struct.pack('<11sB20s', b'USBSTICK   ', 8, b'')]
for p in sys.argv[4:]:
    d = open(p, 'rb').read(); k = max(1, -(-len(d) // (spc * 512))); c = len(F); F += list(range(c + 1, c + k)) + [0x0fffffff]
    b, _, e = os.path.basename(p).upper().partition('.')
    D.append(struct.pack('<11sB8sHHHHI', (b[:8].ljust(8) + e[:3].ljust(3)).encode(), 0x20, b'', c >> 16, 0x6000, 0x5d98, c & 0xffff, len(d)))
    wr(data + (c - 2) * spc, d)
if fat == 32: b = struct.pack('<%dI' % len(F), *F); wr(data, b''.join(D))
elif fat == 16: b = struct.pack('<%dH' % len(F), *[x & 0xffff for x in F]); wr(root, b''.join(D))
else:
    v = sum((x & 0xfff) << (12 * i) for i, x in enumerate(F)); b = v.to_bytes(len(F) * 3 // 2 + 1, 'little'); wr(root, b''.join(D))
if fat == 32: fi[488:496] = struct.pack('<II', n + 2 - len(F), len(F)); wr(ST + 1, fi); wr(ST + 7, fi)
wr(F0, b); wr(F0 + spf, b)
