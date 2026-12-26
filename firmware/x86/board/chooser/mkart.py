#!/usr/bin/env python3
"""mkart.py [preview folder]   (needs Pillow): the chooser's menu as two whole pictures of 800 x 600 dots, one for each selection,
packed (PackBits) into art.h. The look: a grey screen with a picture of each machine, its name under it and an arrow under the chosen one, no other words;
as the start-up disk pickers of dual-boot computers had it. All drawn here; no picture of anyone else's is used.
chooser.c only unpacks the picture of the selection, so what this writes as PNG is dot for dot what the panel shows."""
import os, sys
from PIL import Image, ImageDraw, ImageFont
W, H = 800, 600
HERE = os.path.dirname(os.path.abspath(__file__))
def font(px, bold=True):
    for n in (("arialbd.ttf", "DejaVuSans-Bold.ttf") if bold else ("arial.ttf", "DejaVuSans.ttf")):
        try: return ImageFont.truetype(n, px)
        except OSError: pass
    sys.exit("no font")
F_NAME = font(24)

def grey(im, box, level):
    """dots of a box in a regular pattern: level 1 = a quarter black, 2 = half"""
    x0, y0, x1, y1 = box; p = im.load()
    for y in range(y0, y1):
        for x in range(x0, x1):
            if p[x, y] == 255 and ((level == 1 and x % 2 == 0 and y % 2 == 0) or (level == 2 and (x + y) % 2 == 0)): p[x, y] = 0

def shadow(im, box):
    """a soft dark patch on the grey ground: every second dot"""
    x0, y0, x1, y1 = box; sh = Image.new("L", (W, H), 255); ImageDraw.Draw(sh).ellipse(box, fill=0); p, q = im.load(), sh.load()
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            if q[x, y] == 0 and (x + y) % 2 == 0: p[x, y] = 0

def mac(im, cx, base):
    """a small one-piece computer, seen from the front: 132 wide, 170 high, standing on `base`"""
    d = ImageDraw.Draw(im); w, h = 132, 162; x, y = cx - w // 2, base - h - 8
    shadow(im, (x - 6, base - 12, x + w + 22, base + 8))
    d.rounded_rectangle((x + 8, base - 12, x + w - 8, base), 4, fill=255, outline=0, width=3)          # the foot
    grey(im, (x + 11, base - 9, x + w - 10, base - 2), 2)
    d.rounded_rectangle((x, y, x + w, y + h), 13, fill=255, outline=0, width=3)                         # the case
    grey(im, (x + w - 11, y + 12, x + w - 3, y + h - 10), 2)                                             # its right side in shade
    d.line([(x + w - 12, y + 10), (x + w - 12, y + h - 8)], fill=0)
    d.rounded_rectangle((x + 14, y + 14, x + w - 24, y + 98), 9, fill=255, outline=0, width=2)           # the bezel
    sx0, sy0, sx1, sy1 = x + 22, y + 22, x + w - 32, y + 90
    d.rounded_rectangle((sx0, sy0, sx1, sy1), 6, fill=0)                                                 # the tube
    d.rounded_rectangle((sx0 + 3, sy0 + 3, sx1 - 3, sy1 - 3), 4, fill=255)
    grey(im, (sx0 + 4, sy0 + 12, sx1 - 3, sy1 - 3), 2)                                                   # its desktop
    d.line([(sx0 + 4, sy0 + 11), (sx1 - 4, sy0 + 11)], fill=0)                                           # menu bar
    for i, l in enumerate((8, 10, 7, 12)): d.line([(sx0 + 8 + sum((8, 10, 7, 12)[:i]) + 4 * i, sy0 + 7), (sx0 + 8 + sum((8, 10, 7, 12)[:i]) + 4 * i + l, sy0 + 7)], fill=0, width=2)
    wx, wy = sx0 + 9, sy0 + 18                                                                           # a window on it
    d.rectangle((wx, wy, wx + 44, wy + 38), fill=255, outline=0)
    d.rectangle((wx, wy, wx + 44, wy + 8), fill=255, outline=0)
    for i in range(3): d.line([(wx + 3, wy + 2 + 2 * i), (wx + 41, wy + 2 + 2 * i)], fill=0)
    d.rectangle((wx + 16, wy + 1, wx + 28, wy + 7), fill=255)
    for i, l in enumerate((30, 24, 34, 18)): d.line([(wx + 5, wy + 14 + 6 * i), (wx + 5 + l, wy + 14 + 6 * i)], fill=0)
    d.rectangle((sx1 - 20, sy0 + 20, sx1 - 9, sy0 + 31), fill=255, outline=0)                           # a disk and a bin on the desktop
    d.rectangle((sx1 - 18, sy0 + 22, sx1 - 11, sy0 + 25), fill=0)
    d.rectangle((sx1 - 19, sy1 - 20, sx1 - 10, sy1 - 8), fill=255, outline=0)
    d.line([(sx1 - 21, sy1 - 21), (sx1 - 8, sy1 - 21)], fill=0, width=2)
    d.rectangle((x + 16, y + 114, x + 28, y + 126), fill=255, outline=0, width=2)                       # the badge
    grey(im, (x + 18, y + 116, x + 27, y + 125), 2)
    d.rounded_rectangle((x + 58, y + 116, x + w - 24, y + 123), 2, fill=0)                               # the disk slot
    d.rectangle((x + 80, y + 123, x + 92, y + 127), fill=0)
    d.line([(x + 3, y + 140), (x + w - 13, y + 140)], fill=0)                                            # the seam, the vents under it
    for i in range(12): d.line([(x + 16 + 8 * i, y + 146), (x + 16 + 8 * i, y + 154)], fill=0, width=2)

def pc(im, cx, base):
    """a desktop PC with its monitor and keyboard: 176 wide, 178 high"""
    d = ImageDraw.Draw(im); w = 176; x = cx - w // 2
    shadow(im, (x - 4, base - 14, x + w + 20, base + 8))
    ky = base - 16                                                                                       # the keyboard
    d.polygon([(x + 10, ky), (x + w - 10, ky), (x + w - 2, base), (x + 2, base)], fill=255, outline=0)
    d.line([(x + 10, ky), (x + w - 10, ky), (x + w - 2, base), (x + 2, base), (x + 10, ky)], fill=0, width=2)
    for r in range(3):
        yy = ky + 3 + 4 * r
        for k in range(x + 12 - r, x + w - 12 + r, 6): d.rectangle((k, yy, k + 3, yy + 2), fill=0)
    cy0, cy1 = base - 66, base - 22                                                                     # the case
    d.rounded_rectangle((x, cy0, x + w, cy1), 4, fill=255, outline=0, width=3)
    grey(im, (x + 3, cy1 - 8, x + w - 2, cy1 - 2), 1)
    d.line([(x + 3, cy1 - 9), (x + w - 3, cy1 - 9)], fill=0)
    for i in range(5): d.line([(x + 12, cy0 + 9 + 4 * i), (x + 46, cy0 + 9 + 4 * i)], fill=0)            # vents
    d.ellipse((x + 56, cy0 + 9, x + 66, cy0 + 19), fill=255, outline=0, width=2)                         # the switch and two lamps
    d.rectangle((x + 56, cy0 + 24, x + 60, cy0 + 27), fill=0); d.rectangle((x + 63, cy0 + 24, x + 67, cy0 + 27), outline=0)
    for i in range(2):                                                                                   # two drives
        by = cy0 + 7 + 14 * i
        d.rectangle((x + 84, by, x + w - 10, by + 11), fill=255, outline=0, width=2)
        d.rectangle((x + 92, by + 4, x + w - 34, by + 6), fill=0)
        d.rectangle((x + w - 26, by + 3, x + w - 16, by + 7), fill=0 if i == 0 else 255, outline=0)
    d.rectangle((cx - 22, cy0 - 8, cx + 22, cy0), fill=255, outline=0, width=2)                          # the monitor's foot
    grey(im, (cx - 20, cy0 - 6, cx + 21, cy0), 2)
    mw, mh = 136, 104; mx, my = cx - mw // 2, cy0 - 8 - mh
    d.rounded_rectangle((mx, my, mx + mw, my + mh), 9, fill=255, outline=0, width=3)                     # the monitor
    grey(im, (mx + mw - 9, my + 10, mx + mw - 3, my + mh - 8), 2)
    d.line([(mx + mw - 10, my + 8), (mx + mw - 10, my + mh - 6)], fill=0)
    sx0, sy0, sx1, sy1 = mx + 10, my + 10, mx + mw - 18, my + mh - 20
    d.rounded_rectangle((sx0, sy0, sx1, sy1), 6, fill=0)
    d.rounded_rectangle((sx0 + 3, sy0 + 3, sx1 - 3, sy1 - 3), 4, fill=255)
    grey(im, (sx0 + 4, sy0 + 4, sx1 - 3, sy1 - 3), 2)                                                    # the desktop
    def win(ax, ay, aw, ah, rows):
        d.rectangle((ax, ay, ax + aw, ay + ah), fill=255, outline=0)
        d.rectangle((ax, ay, ax + aw, ay + 8), fill=0)
        d.rectangle((ax + 2, ay + 2, ax + 6, ay + 6), fill=255); d.rectangle((ax + aw - 6, ay + 2, ax + aw - 2, ay + 6), fill=255)
        d.line([(ax + 1, ay + 13), (ax + aw - 1, ay + 13)], fill=0)
        for i, l in enumerate(rows): d.line([(ax + 4, ay + 18 + 5 * i), (ax + 4 + l, ay + 18 + 5 * i)], fill=0)
    win(sx0 + 30, sy0 + 8, 62, 40, (40, 52, 30, 46))
    win(sx0 + 9, sy0 + 24, 50, 38, ())
    for r in range(2):                                                                                   # the front window holds a group of small pictures
        for k in range(3): d.rectangle((sx0 + 14 + 15 * k, sy0 + 42 + 10 * r, sx0 + 21 + 15 * k, sy0 + 48 + 10 * r), fill=255, outline=0)
    for k in range(3): d.rectangle((sx1 - 20 + 6 * k, sy1 - 12, sx1 - 17 + 6 * k, sy1 - 8), fill=255, outline=0)
    for k in range(3): d.ellipse((mx + mw - 44 + 9 * k, my + mh - 14, mx + mw - 39 + 9 * k, my + mh - 9), outline=0)   # its knobs
    d.rectangle((mx + 14, my + mh - 13, mx + 24, my + mh - 10), fill=0)

def label(im, cx, y, s, chosen):
    d = ImageDraw.Draw(im); l, t, r, b = d.textbbox((0, 0), s, font=F_NAME); w = r - l + 28
    d.rounded_rectangle((cx - w // 2, y, cx + w // 2, y + 36), 18, fill=0 if chosen else 255, outline=0, width=2)
    d.text((cx, y + 18), s, font=F_NAME, fill=255 if chosen else 0, anchor="mm")

def arrow(im, cx, y):
    d = ImageDraw.Draw(im)
    d.ellipse((cx - 22, y, cx + 22, y + 44), fill=255, outline=0, width=3)
    d.polygon([(cx, y + 9), (cx - 12, y + 23), (cx - 5, y + 23), (cx - 5, y + 35), (cx + 5, y + 35), (cx + 5, y + 23), (cx + 12, y + 23)], fill=0)

def picture(sel):
    im = Image.new("L", (W, H), 255)
    grey(im, (0, 0, W, H), 1)
    for m, (cx, name, draw) in enumerate(((270, "Macintosh", mac), (530, "Windows", pc))):
        draw(im, cx, 306)
        label(im, cx, 334, name, m == sel)
        if m == sel: arrow(im, cx, 388)
    return im.point(lambda v: 0 if v < 128 else 255)

def bits(im):
    """as the panel's frame has them: 100 bytes a line, bit 7 first, 1 = black"""
    p = im.load(); o = bytearray(W * H // 8)
    for y in range(H):
        for x in range(W):
            if p[x, y] == 0: o[y * 100 + (x >> 3)] |= 0x80 >> (x & 7)
    return bytes(o)

def pack(b):
    """PackBits: n < 128: n + 1 bytes as they are; n > 128: the next byte 257 - n times; 128 ends"""
    o = bytearray(); i = 0
    while i < len(b):
        j = i
        while j < len(b) and j - i < 128 and b[j] == b[i]: j += 1
        if j - i >= 3: o += bytes((257 - (j - i), b[i])); i = j; continue
        j = i
        while j < len(b) and j - i < 128 and not (j + 2 < len(b) and b[j] == b[j + 1] == b[j + 2]): j += 1
        o += bytes((j - i - 1,)) + b[i:j]; i = j
    return bytes(o) + b"\x80"

def unpack(p):
    o = bytearray(); i = 0
    while p[i] != 128:
        n = p[i]; i += 1
        if n < 128: o += p[i:i + n + 1]; i += n + 1
        else: o += bytes((p[i],)) * (257 - n); i += 1
    return bytes(o)

if __name__ == "__main__":
    out = ["/* art.h: the menu's two pictures, written by mkart.py. Do not edit. */\n"]
    for sel in (0, 1):
        im = picture(sel); b = bits(im); p = pack(b); assert unpack(p) == b
        if len(sys.argv) > 1: im.save(os.path.join(sys.argv[1], "menu%d.png" % sel))
        out.append("static const uint8_t art%d[%d] = {\n" % (sel, len(p)) + "".join("\t" + ",".join(str(v) for v in p[i:i + 32]) + ",\n" for i in range(0, len(p), 32)) + "};\n")
        print("picture %d: %d bytes packed" % (sel, len(p)))
    open(os.path.join(HERE, "art.h"), "w", newline="\n").write("".join(out))
