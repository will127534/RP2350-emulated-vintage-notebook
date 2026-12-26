#!/usr/bin/env python3
"""make_vnbmono.py <WINDOWS_3.1.ISO> <outdir> [96|120]
Makes VNBMONO.DRV, a two-colour 800 x 600 display driver for Windows 3.1, from your own copy of VGAMONO.DRV (640 x 480).
Nothing of Microsoft's is in this file but the few bytes that are replaced, 6 at most in one place (they are checked before they are
changed); of the two longer stretches that are replaced only the length and a checksum are here.
The number is what the driver tells programs about dots an inch: 96 (normal fonts, default) or 120 (goes with the 8514 fonts).
Also unpacks the companions that the driver is installed with (grabbers, 8514 fonts): see COMPANIONS.
Segments: 1 blit, text, cursor; 2 enable/disable; 3 scan, control; 4 lines; 5 pixel; 6 scan lines; 7 bitmaps of device-independent kind; 8 data."""
import sys, os, struct, hashlib
import winiso
MD5 = "32458998291f8cf36bcf10e8251bb0bb"            # VGAMONO.DR_ unpacked, 45024 bytes
COMPANIONS = {"VGACOLOR.2G_": "VGACOLOR.2GR", "VGAMONO.2G_": "VGAMONO.2GR", "VGA.3G_": "VGA.3GR", "VGADIB.3G_": "VGADIB.3GR",
    "8514SYS.FO_": "8514SYS.FON", "8514FIX.FO_": "8514FIX.FON", "8514OEM.FO_": "8514OEM.FON", "SSERIFF.FO_": "SSERIFF.FON",
    "SERIFF.FO_": "SERIFF.FON", "COURF.FO_": "COURF.FON", "SYMBOLF.FO_": "SYMBOLF.FON", "SMALLF.FO_": "SMALLF.FON"}
W, H, BPL = 800, 600, 100
SAVE = W*H//8                                      # EA60h: what is under the pointer, 5 x 32 bytes, behind the picture (was 9600h)
WORK = SAVE+160                                    # EB00h: where picture and pointer are put together, 9 x 64 bytes (was 96A0h)
USED = WORK+9*64                                   # ED40h: end of the video memory the driver uses, of 64 KB
FLAG = 0x1b4                                       # a new byte at the end of the data segment, for the VDD (see enable)
w = lambda *v: struct.pack("<%dH" % len(v), *[x & 0xffff for x in v])
h = bytes.fromhex
class Sum:                                         # a longer stretch of the original: its length and MD5 in place of its bytes
    def __init__(s, n, md5): s.n, s.md5 = n, md5
    def __len__(s): return s.n
    def __eq__(s, b): return len(b) == s.n and hashlib.md5(bytes(b)).hexdigest() == s.md5

def patches(dpi):
    P = []
    def p(seg, off, old, new, why): assert len(old) == len(new), why; P.append((seg, off, old, new, why))
    def imm(seg, off, op, old, new, why): p(seg, off, h(op)+w(old), h(op)+w(new), why)   # the word behind an opcode
    # ---- segment 2: the picture's description
    p(2, 0x02, w(640, 480, 80), w(W, H, BPL), "physical device: width, height, bytes a line")
    g = lambda i, old, new, why: p(2, 0x20+2*i, w(*old), w(*new), "GDIINFO "+why)
    g(4, (640, 480), (W, H), "HORZRES, VERTRES")
    g(26, (640, -480), (W, -H), "MM_LOMETRIC viewport (window 2080 x 1560: 208 x 156 mm, the same in SUPERVGA.DRV)")
    g(30, (640, -480), (W, -H), "MM_HIMETRIC viewport")
    g(34, (254, -254), (318, -318), "MM_LOENGLISH viewport, as in SUPERVGA.DRV")
    g(38, (127, -127), (159, -159), "MM_HIENGLISH viewport, as in SUPERVGA.DRV")
    g(42, (127, -127), (159, -159), "MM_TWIPS viewport, as in SUPERVGA.DRV")
    if dpi != 96: g(44, (96, 96), (dpi, dpi), "LOGPIXELSX, LOGPIXELSY")
    # ---- segment 2: setting the mode. Old: mode 11h, tried a second time with the equipment byte set to colour. New, same place:
    old = Sum(0x6a, "7fbaa5587a24eabedf11b70f02786204")
    new = (h("b8000f cd10 aa")                     # 00A0 mov ax,0F00 / int 10 / stosb        the mode to go back to
        + h("b86a00 cd10")                         # 00A6 mov ax,006A / int 10                800 x 600, 16 colours, planar
        + h("b8000f cd10 3c6a 7403 33c0 c3")       # 00AB mov ax,0F00 / int 10 / cmp al,6A / je +3 / xor ax,ax / ret   no such mode: fail
        + h("c6060400ff")                          # 00B7 mov byte [4],FF                     the driver may draw
        + h("0e 07 ba3d01 b80210 cd10")            # 00BC push cs / pop es / mov dx,013D / mov ax,1002 / int 10   VGAMONO's palette: odd = white, even = black
        + h("bac403 b80201 ef")                    # 00C6 mov dx,3C4 / mov ax,0102 / out dx,ax  sequencer map mask = 1: plane 0 only
        + h("f70605000100 7431")                   # 00CD test word [5],1 / jz 0106           __WINFLAGS: protected mode?
        + h("f70605002000 7424")                   # 00D5 test word [5],20 / jz 0101          386 enhanced mode?
        + h("33ff 8ec7 b88416 bb0a00 cd2f")        # 00DD xor di,di / mov es,di / mov ax,1684 / mov bx,000A / int 2F   entry point of the virtual display device
        + h("8cc0 0bc0 7412")                      # 00E9 mov ax,es / or ax,ax / jz 0101
        + h("0e 680101 06 57")                     # 00EF push cs / push 0101 / push es / push di
        + h("b80c00 bb")+w(USED)+h("33d2 be")+w(FLAG)+h("cb")   # 00F5 mov ax,000C / mov bx,ED40 / xor dx,dx / mov si,01B4 / retf   "this much memory is mine" (as SUPERVGA.DRV)
        + h("b80040 cd2f")                         # 0101 mov ax,4000 / int 2F                as before: tell me when the screen is switched
        + h("b80100 c3"))                          # 0106 mov ax,1 / ret
    assert len(new) == len(old) == 0x6a, (len(new), len(old))
    p(2, 0xa0, old, new, "set mode 6Ah, plane 0 only, tell the VDD")
    # ---- segment 1: the pointer
    imm(1, 0x05a, "bf", 0x9600, SAVE, "put back what was under it: from")
    p(1, 0x06b, h("b84b00"), b"\xb8"+w(BPL-5), "  next line of the screen, 5 bytes further")
    imm(1, 0x174, "bf", 0x9600, SAVE, "save what is under it: to")
    imm(1, 0x1ae, "bf", 0x9600, SAVE, "save area to work area: from")
    imm(1, 0x1f8, "81c6", 0x96a0, WORK, "place in the work area")
    imm(1, 0x200, "b8", 80-9, BPL-9, "work area to screen: next line of the screen")
    imm(1, 0x203, "be", 0x96a0, WORK, "  from")
    p(1, 0x23c, h("83e950"), h("83e9")+bytes([BPL]), "  right edge in bytes")
    imm(1, 0x267, "81e9", 480, H, "  bottom edge")
    imm(1, 0x2b6, "b8", 80-9, BPL-9, "screen to work area: next line")
    imm(1, 0x2cd, "bf", 0x96a0, WORK, "  to")
    # address = x / 8 + y * 80, was made with shifts and adds
    p(1, 0x34b, Sum(24, "7c760580f504cb1902bf9c39b2efc6ba"),
        h("96 d1fe d1fe d1fe 52 ba")+w(BPL)+h("f7e2 5a 03f0 c3")+b"\x90"*7,
        "xchg ax,si / sar si,1 x 3 / push dx / mov dx,100 / mul dx / pop dx / add si,ax / ret")
    # ---- segment 1: bit blits
    imm(1, 0x7ed, "81fb", 480, H, "blit: is the target on the visible screen (pointer out of the way)")
    imm(1, 0x7f3, "81fa", 480, H, "  is the source")
    # ---- segment 1: text
    imm(1, 0x1469, "2d", 640, W, "text: clip at the right edge")
    imm(1, 0x146f, "05", 640, W, "  the same")
    imm(1, 0x14b8, "b8", 80, BPL, "text: bytes a line")
    for o in (0x2537, 0x2548): imm(1, o, "81c7", 80, BPL, "text straight to the screen: next line")
    for o in (0x2550, 0x2566, 0x2571, 0x27d3, 0x27ff, 0x283c, 0x2878): imm(1, o, "81c7", 79, BPL-1, "  the same after STOSB")
    # ---- the other drawing segments
    imm(3, 0x39, "be", 639, W-1, "SCANLR: pointer out of the way up to here")
    imm(3, 0x56, "3d", 480, H, "  height")
    imm(3, 0x5b, "bf", 80, BPL, "  bytes a line")
    imm(3, 0x65, "ba", 640, W, "  width")
    imm(4, 0x9c, "bf", 479, H-1, "lines: pointer out of the way, whole screen")
    imm(4, 0x9f, "be", 639, W-1, "  the same")
    imm(5, 0x47, "b8", 80, BPL, "PIXEL: bytes a line")
    imm(6, 0xf1, "b8", 80, BPL, "scan lines: bytes a line")
    imm(7, 0xf18, "c746e6", 80, BPL, "DIBSCREENBLT: bytes a line")
    imm(7, 0x12dd, "c746dc", 80, BPL, "STRETCHDIBITS: bytes a line")
    imm(7, 0x12e2, "c746da", 80, BPL, "  bytes to the next line")
    return P

def build(orig, dpi, show=False):
    assert hashlib.md5(orig).hexdigest() == MD5, "VGAMONO.DRV is not the one this was made for"
    d = bytearray(orig); ne = struct.unpack_from("<I", d, 0x3c)[0]; st = ne+struct.unpack_from("<H", d, ne+0x22)[0]; al = struct.unpack_from("<H", d, ne+0x32)[0]
    seg = lambda n: struct.unpack_from("<H", d, st+8*(n-1))[0] << al
    for s, o, old, new, why in patches(dpi):
        a = seg(s)+o; assert old == d[a:a+len(old)], "%d:%04x %s" % (s, o, why); d[a:a+len(new)] = new
        if show: print("%d:%04X  file %05X  %-26s -> %-26s %s" % (s, o, a, "(%d bytes)" % len(old) if isinstance(old, Sum) else old.hex(), new.hex() if len(new) < 14 else "", why))
    a = st+8*7+6; assert d[a:a+2] == w(0x1b2); d[a:a+2] = w(0x1c0)     # the data segment, 14 bytes longer in memory: room for FLAG (zero at start)
    if show: print("segment table, file %05X  b201 -> c001  data segment grows by 14 bytes for the VDD's flag at 8:%04X" % (a, FLAG))
    if dpi != 96:                                                    # the name says which fonts belong to it: "DISPLAY : 100, 96, 96 : ..."
        a = d.index(b"DISPLAY : 100"); e = d[a:a+24]; n = e.replace(b"100, 96, 96", b"100,%d,%d" % (dpi, dpi)); assert n != e, e; d[a:a+24] = n
    return bytes(d)

if __name__ == "__main__":
    F = winiso.files(sys.argv[1]); out = sys.argv[2]; dpi = int(sys.argv[3]) if len(sys.argv) > 3 else 96; assert dpi in (96, 120)
    os.makedirs(out, exist_ok=True); d = build(winiso.unpack(F["VGAMONO.DR_"]), dpi, True); n = "VNBMONO.DRV" if dpi == 96 else "VNBMONOL.DRV"
    open(os.path.join(out, n), "wb").write(d); print(n, len(d), hashlib.md5(d).hexdigest())
    for a, b in COMPANIONS.items(): open(os.path.join(out, b), "wb").write(winiso.unpack(F[a]))
