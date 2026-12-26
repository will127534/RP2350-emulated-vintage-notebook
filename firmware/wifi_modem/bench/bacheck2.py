#!/usr/bin/env python3
"""bacheck2.py <port> <image> <media offset> : take a screenshot of the Pi test Mac and find the Bad Apple frame it shows,
by decoding the video file independently. Exact match with one frame near the player's tick = pass."""
import socket, sys, struct
port, img, off = int(sys.argv[1]), sys.argv[2], int(sys.argv[3])
s = socket.create_connection(("127.0.0.1", port)); f = s.makefile("r")
def cmd(c):
    s.sendall((c + "\n").encode()); return f.readline().strip()
def peek(a, n):
    r = cmd("peek %x %d" % (a, n)); return bytes(int(x, 16) for x in r.split()[1:])
cmd("shot chk.pbm")
a5 = struct.unpack(">I", peek(0x904, 4))[0]
tick = struct.unpack(">H", peek(a5 - 48, 2))[0]
top, left = struct.unpack(">H", peek(a5 - 54, 2))[0], struct.unpack(">H", peek(a5 - 52, 2))[0]
d = open("chk.pbm", "rb").read(); px = d.split(b"\n", 2)[2]
m = open(img, "rb"); m.seek(off); hd = m.read(24)
magic, ver, w, h, rb, ft, tt, abt, codec, fc, _ = struct.unpack(">4s10H", hd)
want = tick // ft + 1
frame = bytearray(rb * h); hist = []
if ver == 3:                                    # raw film: a header block, then fixed records with the frame first
    rec = (rb * h + ft * abt + 511) // 512 * 512
    lo = max(0, want - 10)
    for n in range(lo, min(fc, want + 2)):
        m.seek(off + 512 + n * rec); hist.append(m.read(rb * h))
    want = lo + len(hist) - 1
    ft = 0
for n in range(want + 1 if ft else 0):
    for t in range(ft):
        m.read(abt)
        if t == 0:
            ln = struct.unpack(">H", m.read(2))[0]; c = m.read(ln); i = o = 0
            while o < rb * h:
                k = c[i]; i += 1
                if k == 128: continue
                if k < 128:
                    for j in range(k + 1): frame[o + j] ^= c[i + j]
                    i += k + 1; o += k + 1
                else:
                    r = 257 - k; b = c[i]; i += 1
                    if b:
                        for j in range(r): frame[o + j] ^= b
                    o += r
    hist.append(bytes(frame)); hist = hist[-8:]
for inv in (0, 255):
    scr = b"".join(bytes(x ^ inv for x in px[(top + y) * 100 + left:(top + y) * 100 + left + rb]) for y in range(h))
    for k, fr in enumerate(hist):
        if fr == scr:
            print("PASS tick %d: window shows frame %d exactly (%d bytes set)" % (tick, want - len(hist) + 1 + k, sum(1 for b in fr if b))); sys.exit(0)
best = min((sum(1 for a, b in zip(fr, scr) if a != b), want - len(hist) + 1 + k) for k, fr in enumerate(hist))
print("FAIL tick %d: nearest frame %d differs in %d bytes" % (tick, best[1], best[0]))
