"""modes.py <port> <log> : drives refrec (booted from mkboot.py's floppy) through the BIOS's modes, with text, dots, scrolling,
cursor shapes, palettes and split screens, and marks a frame after each step. Needs refrec started with boot.ini."""
import socket, sys
s = socket.create_connection(("127.0.0.1", int(sys.argv[1]))); f = s.makefile("r")
def c(x):
    s.sendall((x + "\n").encode()); return f.readline().strip()
def i10(ax, bx=0, cx=0, dx=0, bp=0):
    r = c("int10 %x %x %x %x %x" % (ax, bx, cx, dx, bp))
    if "no answer" in r: print("int10 %04x: %s" % (ax, r))
    return r
c("wait 300")
print(c("rec " + sys.argv[2]))
n = 0
def frame(t):
    c("frame " + t)
def text(t, attr=7):
    for ch in t:
        if ch == "\n": i10(0x0e0d); i10(0x0e0a)
        else: i10(0x0e00 | ord(ch), attr)
for m in (0, 1, 2, 3, 7, 4, 5, 6, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x6a):
    r = i10(m); r2 = i10(0x0f00); print("mode %02x -> %s" % (m, r2))
    frame("m%02x_empty" % m)
    if m == 0x6a and "6a" not in r2.split()[2]: continue
    text("Mode %02x\nThe quick brown fox\n" % m, 0x0e if m > 8 else 7)
    gfx = m in (4, 5, 6) or m >= 0x0d
    if not gfx:
        for a in range(256):
            i10(0x0200, 0, 0, (4 + a // 32) << 8 | (a % 32)); i10(0x0941 + a % 26, a, 1)
        i10(0x0200, 0, 0, 0x0d00); i10(0x09c4, 0x1f, 20); i10(0x0200, 0, 0, 0x0e00); i10(0x09b1, 0x30, 20)
        frame("m%02x_attr" % m)
        i10(0x1003, 0); frame("m%02x_bright" % m); i10(0x1003, 1)
        i10(0x0100, 0, 0x0007); frame("m%02x_blockcur" % m)
        i10(0x0100, 0, 0x2000); frame("m%02x_nocur" % m)
        i10(0x0601, 0x4e00, 0x0202, 0x0a14); frame("m%02x_scroll" % m)
        i10(0x0500 | 1); text("page one"); frame("m%02x_page1" % m); i10(0x0500)
    else:
        for i in range(60):
            i10(0x0c00 | (i & 15) | (0x80 if i % 7 == 0 else 0), 0, 20 + i * 3, 60 + i)
        i10(0x0601, 0x0300, 0x0000, 0x0a14); frame("m%02x_dots" % m)
        for p, v in ((0x3d4, 0x0d), (0x3d5, 0x28), (0x3d4, 0x18), (0x3d5, 0x60), (0x3d4, 7), (0x3d5, 0x0f), (0x3d4, 9), (0x3d5, 0)):
            pass
for a, name in ((0x1112, "8x8"), (0x1111, "8x14"), (0x1114, "8x16")):
    i10(3); i10(a); text("font %s\n" % name + "The lazy dog \xda\xc4\xc4\xbf\n" * 12); frame("font" + name)
i10(0x12); i10(0x1010, 5, 0x1020, 0x3000); i10(0x1000, 0x0c05); i10(0x1001, 0x0200); text("palette", 5); frame("pal12")
i10(0x4f02, 0x0102); r = i10(0x4f03); print("VBE 102h -> " + r); text("800 x 600\n" * 5, 0x0b); frame("vbe102")

i10(3); text("back in mode 3"); frame("back3")
print(c("recstop"))
