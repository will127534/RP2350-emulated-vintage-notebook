"""winiso.py : read a Windows 3.1 ISO: its flat root directory, and unpack KWAJ (method 3, LZ + Huffman) and SZDD files.
  python winiso.py <iso> <outdir> <NAME.EX_> ...    unpack files (NAME.EX_ is written under the name given in its header, else as is)"""
import struct, sys, os

def files(iso):
    d = open(iso, "rb").read()
    e, z = struct.unpack_from("<I", d, 16*2048+156+2)[0], struct.unpack_from("<I", d, 16*2048+156+10)[0]
    r, p = {}, e*2048
    while p < e*2048+z:
        l = d[p]
        if l == 0: p = (p//2048+1)*2048; continue
        x, y = struct.unpack_from("<I", d, p+2)[0], struct.unpack_from("<I", d, p+10)[0]
        nm = d[p+33:p+33+d[p+32]].decode("latin1").split(";")[0].rstrip("\0.")
        if d[p+32] > 1 and not d[p+25] & 2: r[nm.upper()] = d[x*2048:x*2048+y]
        p += l
    return r

def szdd(d):
    n = struct.unpack_from("<I", d, 10)[0]
    w = bytearray(b" "*4096); p = 4080; o = bytearray(); i = 14
    while len(o) < n:
        f = d[i]; i += 1
        for b in range(8):
            if len(o) >= n: break
            if f >> b & 1: o.append(d[i]); w[p] = d[i]; i += 1; p = (p+1) & 4095
            else:
                a = d[i] | (d[i+1] & 0xf0) << 4; l = (d[i+1] & 15)+3; i += 2
                for k in range(l): c = w[(a+k) & 4095]; o.append(c); w[p] = c; p = (p+1) & 4095
    return bytes(o[:n])

class Bits:
    def __init__(s, d, i): s.d = d[i:]+b"\0"*8; s.p = 0
    def get(s, n):
        r = 0
        for _ in range(n): r = r << 1 | (s.d[s.p >> 3] >> (7-(s.p & 7)) & 1); s.p += 1
        return r

def tree(b, typ, n):
    if typ == 0: L = [{16: 4, 32: 5, 64: 6, 256: 8}[n]]*n
    elif typ == 1:
        c = b.get(4); L = [c]
        for _ in range(n-1):
            if b.get(1):
                if b.get(1): c = b.get(4)
                else: c += 1
            L.append(c)
    elif typ == 2:
        c = b.get(4); L = [c]
        for _ in range(n-1):
            s = b.get(2); c = b.get(4) if s == 3 else c+s-1
            L.append(c)
    elif typ == 3: L = [b.get(4) for _ in range(n)]
    else: raise ValueError("tree type %d" % typ)
    t, code = {}, 0
    for l in range(1, 17):
        for s in range(n):
            if L[s] == l: t[(l, code)] = s; code += 1
        code <<= 1
    return t

def sym(b, t):
    c = l = 0
    while 1:
        c = c << 1 | b.get(1); l += 1
        if (l, c) in t: return t[(l, c)]
        assert l < 17, "bad code"

def kwaj(d):
    m, off, fl = struct.unpack_from("<HHH", d, 8)
    assert m == 3 and fl & 1, "KWAJ method %d" % m
    n = struct.unpack_from("<I", d, 14)[0]
    b = Bits(d, off); ty = [b.get(4) for _ in range(6)]
    m1, m2, ll, of, li = [tree(b, ty[i], k) for i, k in enumerate((16, 16, 32, 64, 256))]
    o = bytearray(b" "*4096); run = 0
    while len(o) < n+4096:
        l = sym(b, m2 if run else m1)
        if l:
            run = 0; a = sym(b, of) << 6; a |= b.get(6)
            a = a or 4096
            for _ in range(l+2): o.append(o[-a])
        else:
            l = sym(b, ll)+1; run = l != 32
            for _ in range(l): o.append(sym(b, li))
    return bytes(o[4096:4096+n])

def unpack(d):
    return kwaj(d) if d[:4] == b"KWAJ" else szdd(d) if d[:4] == b"SZDD" else d

if __name__ == "__main__":
    F = files(sys.argv[1]); os.makedirs(sys.argv[2], exist_ok=True)
    for n in sys.argv[3:]:
        u = unpack(F[n]); open(os.path.join(sys.argv[2], n), "wb").write(u); print(n, len(F[n]), "->", len(u))
