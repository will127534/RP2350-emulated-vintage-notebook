#!/usr/bin/env python3
"""gen_fuzz.py <seed> <mode> <out dir> : a 64 KB "BIOS" made of random instructions, and an ini file to run it with cosim.
Modes: real, pm16, pm32 (protected mode, ring 0, 16- or 32-bit code), pg16, pg32 (the same with paging: read-only, missing and
swapped pages), v86, us16, us32 (paging, the blocks run in virtual-8086 mode with IOPL 0 or 3, or in ring 3; some pages are
for ring 0 only; exceptions and interrupts arrive in ring 0). The ROM fills 10000-8FFFF with pseudo-random data, then runs block after block, for ever: load segments, all
registers from that data, and the flags; then about 20 random instructions. Any exception or interrupt goes on with the next block.
Every run sees other data, since the blocks change it. Only instructions a 386 has, and none whose behaviour CONTRACT.md 9 calls a
reference error; no HLT, no far transfers but to the next instruction, no port but 80h (written) and 21h (read)."""
import random, struct, sys
seed, mode, out = int(sys.argv[1]), sys.argv[2], sys.argv[3]
rnd = random.Random("%d %s" % (seed, mode))
R = rnd.randrange
PM = mode != "real"; C32 = mode in ("pm32", "pg32", "us32"); USER = mode in ("v86", "us16", "us32"); V86 = mode == "v86"; PG = mode in ("pg16", "pg32") or USER
if mode not in ("real", "pm16", "pm32", "pg16", "pg32", "v86", "us16", "us32"): sys.exit(__doc__)
KEEPSP = PG and not USER                              # a fault on the ring 0 stack while delivering a fault ends the reference
w16 = lambda v: struct.pack("<H", v & 0xffff)
w32 = lambda v: struct.pack("<I", v & 0xffffffff)
def o16(b): return (b"\x66" if C32 else b"") + b      # an instruction with 16-bit operands
def o32(b): return (b"" if C32 else b"\x66") + b
NSEL = 14                                              # data selectors 10h.. ; see gdt below

def imm(n):
    v = rnd.choice([0, 1, 2, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff, 0x10, 0x55555555]) if R(3) == 0 else R(1 << 32)
    return (v & ((1 << 8 * n) - 1)).to_bytes(n, "little")
def r8(): return R(8)
def noesp(r): return r if not KEEPSP or r != 4 else rnd.choice([0, 1, 2, 3, 5, 6, 7])
def modrm(a16, reg, mem=None):
    """modrm + sib + displacement; mem: True memory, False register, None either"""
    if mem is None: mem = R(5) < 3
    if not mem: return bytes([0xc0 | reg << 3 | noesp(r8())])
    mod = rnd.choice([0, 1, 1, 2])
    rm = r8()
    b = bytes([mod << 6 | reg << 3 | rm])
    if a16:
        if mod == 0 and rm == 6: return b + imm(2)
        return b + (imm(1) if mod == 1 else imm(2) if mod == 2 else b"")
    base = rm
    if rm == 4:
        sib = R(256); b += bytes([sib]); base = sib & 7
    if mod == 0 and base == 5: return b + w32(R(0x10000))
    if mod == 1: return b + imm(1)
    if mod == 2: return b + w32(R(0x20000) - 0x10000)
    return b

def one(off):
    """one random instruction (or a short fixed group) at offset off"""
    k = R(100)
    p = b""
    op16, ad16 = not C32, not C32
    if R(4) == 0: p += b"\x66"; op16 = not op16
    if R(6) == 0: p += b"\x67"; ad16 = not ad16
    if R(8) == 0: p += bytes([rnd.choice([0x26, 0x2e, 0x36, 0x3e, 0x64, 0x65])])
    p = bytes(rnd.sample(list(p), len(p)))
    n = 2 if op16 else 4
    reg = noesp(r8()); m = lambda mem=None, r=None: modrm(ad16, reg if r is None else r, mem)
    if k < 22:                                          # ALU r/m,r  r,r/m  acc,imm
        o = R(8) << 3 | R(6)
        if o & 7 == 4: return p + bytes([o]) + imm(1)
        if o & 7 == 5: return p + bytes([o]) + imm(n)
        return p + bytes([o]) + m()
    if k < 32:
        o = rnd.choice([0x80, 0x81, 0x82, 0x83])
        return p + bytes([o]) + m(None, R(8)) + imm(n if o == 0x81 else 1)
    if k < 38: return p + bytes([rnd.choice([0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x8b])]) + m()
    if k < 47:                                          # shifts
        o = rnd.choice([0xc0, 0xc1, 0xd0, 0xd1, 0xd2, 0xd3])
        return p + bytes([o]) + m(None, R(8)) + (imm(1) if o < 0xd0 else b"")
    if k < 53:                                          # F6 F7: TEST NOT NEG MUL IMUL DIV IDIV
        o = rnd.choice([0xf6, 0xf7]); g = R(8)
        return p + bytes([o]) + m(None, g) + ((imm(1) if o == 0xf6 else imm(n)) if g < 2 else b"")
    if k < 56:
        o = rnd.choice([0xfe, 0xff, 0xff])
        return p + bytes([o]) + m(None, R(2) if o == 0xfe else rnd.choice([0, 1, 6]))
    if k < 60:
        o = R(16) + 0x40
        if o & 7 == 4 and KEEPSP: o ^= 1
        return p + bytes([o])
    if k < 64:
        o = rnd.choice([0x50, 0x58]) + R(8)
        if o == 0x5c and KEEPSP: o = 0x58
        return p + bytes([o])
    if k < 72:                                          # 0F
        j = R(13)
        if j == 0: return p + b"\x0f" + bytes([0x90 + R(16)]) + m()
        if j == 1: return p + b"\x0f" + bytes([rnd.choice([0xa3, 0xab, 0xb3, 0xbb])]) + m()
        if j == 2: return p + b"\x0f\xba" + m(None, 4 + R(4)) + imm(1)
        if j == 3: return p + b"\x0f" + bytes([rnd.choice([0xa4, 0xac])]) + m() + imm(1)
        if j == 4: return p + b"\x0f" + bytes([rnd.choice([0xa5, 0xad])]) + m()
        if j == 5: return p + b"\x0f\xaf" + m()
        if j < 8: return p + b"\x0f" + bytes([rnd.choice([0xb6, 0xb7, 0xbe, 0xbf])]) + m()
        if j < 10: return p + b"\x0f" + bytes([rnd.choice([0xbc, 0xbd])]) + m()
        if j == 10: return p + b"\x0f" + bytes([rnd.choice([2, 3])]) + m()
        if j == 11: return p + b"\x0f\x00" + m(None, rnd.choice([0, 1, 4, 5]))
        return p + b"\x0f\x01" + (m(None, 4) if R(2) else m(True, R(2)))
    if k < 75:
        o = rnd.choice([0x69, 0x6b])
        return p + bytes([o]) + m() + imm(n if o == 0x69 else 1)
    if k < 79:                                          # strings
        rep = R(3); s = bytes([rnd.choice([0xa4, 0xa5, 0xa6, 0xa7, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf])])
        if not rep: return p + s
        return o32(b"\xb9") + w32(R(40) if R(6) else R(5000)) + bytes([0xf1 + rep]) + p + s
    if k < 82:
        o = rnd.choice([0xa0, 0xa1, 0xa2, 0xa3])
        return p + bytes([o]) + (w16(R(65536)) if ad16 else w32(R(0x18000)))
    if k < 84:
        o = 0xb0 + R(16)
        if o == 0xbc and KEEPSP: o = 0xb8
        return p + bytes([o]) + imm(1 if o < 0xb8 else n)
    if k < 86: return p + (b"\xc6" + m(None, 0) + imm(1) if R(2) else b"\xc7" + m(None, 0) + imm(n))
    if k < 87: return p + (b"\x8d" if R(3) else b"\x62") + m(True)
    if k < 92:
        o = rnd.choice([0x27, 0x2f, 0x37, 0x3f, 0x98, 0x99, 0x9c, 0x9e, 0x9f, 0xf5, 0xf8, 0xf9, 0xfc, 0xfd, 0xd6, 0xd7, 0x90, 0x91, 0x92,
                        0x93, 0x95, 0x96, 0x97, 0xfa, 0xfb, 0x60, 0x61, 0x9d, 0x9d, 0xd4, 0xd5, 0x68, 0x6a, 0xce, 0x9b])
        if o in (0xd4, 0xd5, 0x6a): return p + bytes([o]) + imm(1)
        if o == 0x68: return p + b"\x68" + imm(n)
        return p + bytes([o])
    if k < 93: return p + bytes([0xc8]) + w16(R(64)) + bytes([rnd.choice([0, 0, 1, 2, 3])]) if R(2) or KEEPSP else p + b"\xc9"
    if k < 94:                                          # segments
        j = R(6)
        if j == 0: return p + b"\x8c" + m(None, R(6))
        if j == 1: return p + b"\x8e" + m(None, rnd.choice([0, 4, 5]))
        if j == 2: return p + bytes([rnd.choice([0x06, 0x0e, 0x16, 0x1e])])
        if j == 3: return p + (b"\x07" if R(2) else b"\x0f" + bytes([rnd.choice([0xa0, 0xa1, 0xa8, 0xa9])]))
        if j == 4: return p + (b"\xc4" if R(2) else b"\x0f" + bytes([rnd.choice([0xb4, 0xb5])])) + m(True)
        return p + b"\x63" + m()                        # ARPL
    if k < 97:                                          # a jump over the next instruction, or not
        j = R(4)
        if j < 2:
            nx = b"\x90" * 9
            while len(nx) > 8: nx = one(off + 2)
            return bytes([0x70 + R(16) if j else 0xe0 + R(4), len(nx)]) + nx
        nx = one(off + (6 if C32 else 4))
        return b"\x0f" + bytes([0x80 + R(16)]) + (w32(len(nx)) if C32 else w16(len(nx))) + nx
    cs = 0xf000 if V86 or not PM else 0x8b if USER else 8
    j = R(8)
    if j == 0: return b"\xe8" + (w32(0) if C32 else w16(0))
    if j == 1: return b"\x9a" + (w32(off + 7) if C32 else w16(off + 5)) + w16(cs)
    if j == 2:                                          # PUSHF, PUSH CS, PUSH off, IRET
        c = b"\x9c\x0e" + b"\x68"; nw = 4 if C32 else 2
        return c + (off + len(c) + nw + 1).to_bytes(nw, "little") + b"\xcf"
    if j == 3:
        c = b"\x0e\x68"; nw = 4 if C32 else 2
        return c + (off + len(c) + nw + 1).to_bytes(nw, "little") + b"\xcb"
    if j == 4: return b"\xcd" + bytes([R(256)]) if R(3) == 0 else b"\xcc" if R(2) else p + b"\x0f\x20" + bytes([0xc0 | rnd.choice([0, 2, 3]) << 3 | reg])
    if j == 5: return b"\xe6\x80" if R(2) else b"\xe4\x21"
    if j == 6 and PG: return b"\x0f\x20\xd8\x0f\x22\xd8"   # MOV EAX,CR3; MOV CR3,EAX
    return p + b"\x8f" + modrm(ad16, 0, True)

def goto_next_setup(nxt):
    """DS = 0 based; [500h] = offset of the next block"""
    if not PM: return b"\x31\xc0\x8e\xd8\xc7\x06\x00\x05" + w16(nxt)
    if C32: return b"\x66\xb8\x10\x00\x8e\xd8\xc7\x05" + w32(0x500) + w32(nxt)
    return b"\xb8\x10\x00\x8e\xd8\x66\xc7\x06\x00\x05" + w32(nxt)

def user_block(off, nxt):
    """ring 0 part: registers, then IRETD to the body; the body ends with HLT, which is a #GP there"""
    b = goto_next_setup(nxt)
    sel = lambda: 0x1b + 8 * R(8) if R(40) else rnd.choice([0, 3, 0x5b, 0x63, 0x8b, 0x73])
    if not V86:
        for x in (0xc0, 0xe0, 0xe8, 0xd8): b += o16(b"\xb8" + w16(0x1b + 8 * R(8))) + b"\x8e" + bytes([x])
    b += o16(b"\xb8\x10\x00") + b"\x8e\xd0" + o32(b"\xbc") + w32(R(0x64000, 0x75000)) + o32(b"\x61")
    for r in rnd.sample([0, 1, 2, 3, 5, 6, 7], 5): b += o32(b"\x81" + bytes([0xe0 | r])) + w32(0x3fff)
    b += o32(b"\xbc") + w32(0x7000)
    fl = (R(1 << 12) & 0xcd5) | (0x200 if R(4) == 0 else 0) | 2 | rnd.choice([0, 0x3000])
    if V86: fr = [R(0x1000, 0x8000) for _ in range(4)] + [R(0x1000, 0x8000), R(0x10000), fl | 0x20000, 0xf000]
    else: fr = [0x7b if C32 else 0x83, R(0x1000, 0xe000), fl, 0x8b]
    for v in fr: b += o32(b"\x68" + w32(v))
    b += o32(b"\x68" + w32(off + len(b) + len(o32(b"\x68" + w32(0))) + len(o32(b"\xcf")))) + o32(b"\xcf")
    for _ in range(R(12, 28)): b += one(off + len(b))
    return b + b"\xf4" * 5

def block(off, nxt):
    if USER: return user_block(off, nxt)
    b = goto_next_setup(nxt)
    for s in (0xc0, 0xe0, 0xe8, 0xd0, 0xd8):            # ES FS GS SS DS
        if PM:
            sel = 0x18 + 8 * R(8)
            if s in (0xc0, 0xe0, 0xe8) and R(30) == 0: sel = rnd.choice([0, 3, 0x58, 0x60, 0x68, 0x70, 0x7ff8])   # null, not present, system, code, past the end
            if s == 0xd0: sel = 0x78 if C32 else 0x80   # the stack: always mapped
            b += o16(b"\xb8" + w16(sel))
        else: b += b"\xb8" + w16(R(0x1000, 0x8000))
        if s == 0xd0: b += b"\x8e\xd0" + o32(b"\xbc") + w32(R(0x1000, 0xe000))
        else: b += b"\x8e" + bytes([s])
    b += o32(b"\x61")                                   # POPAD
    for r in rnd.sample([0, 1, 2, 3, 5, 6, 7], 5): b += o32(b"\x81" + bytes([0xe0 | r])) + w32(0x3fff)   # AND r,3FFF
    fl = (R(1 << 12) & 0xcd5) | (0x200 if R(4) == 0 else 0) | 2
    b += o32(b"\x68" + w32(fl)) + o32(b"\x9d")
    for _ in range(R(12, 28)): b += one(off + len(b))
    return b + b"\xe9" + (w32(nxt - (off + len(b) + 5)) if C32 else w16(nxt - (off + len(b) + 3)))

rom = bytearray(b"\xf4" * 65536)
def desc(base, limit, typ, fl): return struct.pack("<HHBBBB", limit & 0xffff, base & 0xffff, base >> 16 & 0xff, typ, fl << 4 | limit >> 16, base >> 24)
GDT, H = 0xfe00, 0xfd00
g = [bytes(8), desc(0xf0000, 0xfffff, 0x9b, 0xc if C32 else 8), desc(0, 0xfffff, 0x93, 0xc)]           # 0, 8 code, 10 flat
D3 = 0x60 if USER else 0
g += [desc(0x10000 + 0xe000 * i + R(0x800), 0xffff, 0x93 | D3, R(2) << 2) for i in range(8)]                    # 18..50 data
g += [desc(0x20000, 0xffff, 0x13, 0), desc(0x7400, 0x67, 0x89, 0), desc(0x20000, 0xffff, 0x9b, 0), desc(0x30000, 0xffff, 0x91 | D3, 0)]   # 58 not present, 60 TSS, 68 code, 70 read-only
g += [desc(0x64000, 0xffff, 0x93 | D3, 4), desc(0x64000, 0xffff, 0x93 | D3, 0), desc(0xf0000, 0xfffff, 0xfb, 0xc if C32 else 8)]                                      # 78, 80 stack, 88 ring 3 code
rom[GDT:GDT + 8 * len(g)] = b"".join(g)
rom[0xfdf0:0xfdf6] = struct.pack("<HI", 8 * len(g) - 1, 0xf0000 + GDT)
rom[0xfdf8:0xfdfe] = struct.pack("<HI", 0x7ff, 0x800)
# handler of everything: end of interrupt, stack, next block
h = b"\xb0\x20\xe6\x20"
if not PM: h += b"\x31\xc0\x8e\xd8\x8e\xd0\xbc\x00\x70\xff\x26\x00\x05"
else: h += o16(b"\xb8\x10\x00") + b"\x8e\xd8\x8e\xd0" + o32(b"\xbc") + w32(0x7000) + (b"\xff\x25" + w32(0x500) if C32 else b"\xff\x26\x00\x05")
rom[H:H + len(h)] = h
# start
s = b"\xfa\xfc\x31\xc0\x8e\xd0\xbc\x00\x70"
s += b"\x66\xba" + w32(R(1 << 32)) + b"\xbb\x00\x10"                                                       # EDX seed, BX segment
s += b"\x8e\xc3\x31\xff" + b"\x66\x69\xd2" + w32(0x19660d) + b"\x66\x81\xc2" + w32(0x3c6ef35f) + b"\x66\x89\xd0\x66\xc1\xc8\x10\x66\xab\x85\xff"
s += b"\x75" + bytes([(s.index(b"\x66\x69\xd2") - len(s) - 2) & 255])
s += b"\x81\xc3\x00\x10\x81\xfb\x00\x90\x72" + bytes([(s.index(b"\x8e\xc3") - len(s) - 10) & 255])
if not PM:
    s += b"\x31\xc0\x8e\xc0\x31\xff\xb9\x00\x01\x66\xb8" + w32(0xf0000000 | H) + b"\xf3\x66\xab"
else:
    gt = 0x8e00 if R(4) else 0x8f00
    if not C32 and not V86 and R(3) == 0: gt = 0x8600                                                                  # 16-bit gates
    s += b"\x31\xc0\x8e\xc0\xbf\x00\x08\xb9\x00\x01" + b"\x66\xb8" + w32(8 << 16 | H) + b"\x66\xab\x66\xb8" + w32(gt) + b"\x66\xab\xe2" + bytes([256 - 18])   # (8 + 2 bytes of MOV/STOSD twice, LOOP 2)
    if PG:
        s += b"\xbf\x00\x20\x31\xc0\xb9\x00\x08\xf3\xab"                                                   # directory at 2000, tables at 3000, 4000
        s += b"\x66\xc7\x06\x00\x20" + w32(0x3007) + b"\x66\xc7\x06\x04\x20" + w32(0x4007)
        s = s.replace(b"\x66\xc7\x06", b"\x26\x66\xc7\x06")
        s += b"\xbf\x00\x30\xb9\x00\x08\x66\xb8" + w32(7) + b"\x66\xab\x66\x05" + w32(0x1000) + b"\xe2" + bytes([256 - 10])
        pages = [i for i in range(0x10, 0x90) if not 0x64 <= i < 0x76]; a = rnd.sample(pages, 24)
        for i in range(0, 12, 2):                                                                          # swapped
            s += b"\x26\x66\xc7\x06" + w16(0x3000 + 4 * a[i]) + w32(a[i + 1] << 12 | 7) + b"\x26\x66\xc7\x06" + w16(0x3000 + 4 * a[i + 1]) + w32(a[i] << 12 | 7)
        for i in a[12:18]: s += b"\x26\x66\xc7\x06" + w16(0x3000 + 4 * i) + w32(i << 12 | 5)               # read-only
        for i in a[18:]: s += b"\x26\x66\xc7\x06" + w16(0x3000 + 4 * i) + w32(0)                           # missing
        if USER:
            lo = lambda f, n, v: b"\xbf" + w16(0x3000 + 4 * f) + b"\xb9" + w16(n) + b"\x66\xb8" + w32(f << 12 | v) + b"\x66\xab\x66\x05" + w32(0x1000) + b"\xe2" + bytes([256 - 10])
            s += lo(0, 16, 3) + lo(0xf0, 16, 5)                                                                # ring 0 only; the ROM read-only
            for i in rnd.sample([i for i in pages if i not in a], 5): s += b"\x26\x66\xc7\x06" + w16(0x3000 + 4 * i) + w32(i << 12 | 3)
            s += b"\x26\x66\xc7\x06\x04\x74" + w32(0x7000) + b"\x26\x66\xc7\x06\x08\x74" + w32(0x10)          # TSS: ESP0, SS0
        s += b"\x66\xb8" + w32(0x2000) + b"\x0f\x22\xd8"
    s += b"\x2e\x66\x0f\x01\x16\xf0\xfd\x2e\x66\x0f\x01\x1e\xf8\xfd"
    s += b"\x66\xb8" + w32((0x80000001 | (0x10000 if R(2) else 0)) if PG else 1) + b"\x0f\x22\xc0"
    s += b"\xea" + w16(len(s) + 5) + w16(8)
    if USER: s += o16(b"\xb8\x60\x00") + b"\x0f\x00\xd8"                                                   # LTR
off = len(s)
rom[0:off] = s
blocks = 0
while True:
    b = block(off, 0)
    if off + 2 * len(b) + 200 > H: break
    nxt = off + len(b)
    # patch the two places that hold nxt
    p1 = b.index(goto_next_setup(0)) + len(goto_next_setup(0)) - (4 if PM else 2)
    b = bytearray(b)
    b[p1:p1 + (4 if PM else 2)] = w32(nxt) if PM else w16(nxt)
    if not USER: b[-(4 if C32 else 2):] = bytes(4 if C32 else 2)
    rom[off:nxt] = b
    off = nxt; blocks += 1
rom[off:off + 5] = b"\xe9" + (w32(len(s) - off - 5) if C32 else w16(len(s) - off - 3) + b"\x90\x90")
rom[0xfff0:0xfff5] = b"\xea\x00\x00\x00\xf0"
name = "%s/fuzz_%s_%d" % (out, mode, seed)
open(name + ".bin", "wb").write(rom)
open(name + ".ini", "w").write("[pc]\nbios = %s.bin\nvga_bios = ../vgabios.bin\nmem_size = 2M\nvga_mem_size = 256K\nfill_cmos = 1\n[display]\nwidth = 720\nheight = 480\n[cpu]\ngen = 3\nfpu = 0\n" % name)
print(name + ".ini", blocks, "blocks")
