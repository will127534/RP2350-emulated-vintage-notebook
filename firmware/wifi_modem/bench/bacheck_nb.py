"""bacheck_nb.py <fbp.hex> <media.bin> <tick> <top> <left> : does the notebook's window show a frame of the film exactly?"""
import struct, sys
fb, media, tick, top, left = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
w = [int(x, 16) for l in open(fb) for x in l.split()]; px = b"".join(struct.pack("<I", x) for x in w)[:60000]
m = open(media, "rb"); hd = m.read(24)
magic, ver, wd, h, rb, ft, tt, abt, codec, fc, _ = struct.unpack(">4s10H", hd)
want = tick // ft + 1
frame = bytearray(rb * h); hist = []
if ver == 3:                                    # raw film: a header block, then fixed records with the frame first
    rec = (rb * h + ft * abt + 511) // 512 * 512
    lo = max(0, want - 12)
    for n in range(lo, min(fc, want + 2)):
        m.seek(512 + n * rec); hist.append(m.read(rb * h))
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
scr = b"".join(px[(top + y) * 100 + left:(top + y) * 100 + left + rb] for y in range(h))
for k, fr in enumerate(hist):
    if fr == scr:
        print("PASS tick %d: the notebook's window shows frame %d exactly (%d of %d bytes set)" % (tick, want - len(hist) + 1 + k, sum(1 for b in fr if b), len(fr))); sys.exit(0)
# caught while the frame was being copied to the screen: upper rows of one frame, the rest of the one before
for k in range(1, len(hist)):
    new, old = hist[k], hist[k - 1]
    rows = [scr[y * rb:(y + 1) * rb] for y in range(h)]
    cut = 0
    while cut < h and rows[cut] == new[cut * rb:(cut + 1) * rb]: cut += 1
    half = rb // 2                              # the copy moves a row in two halves: the row it was in may be half done
    if cut < h and rows[cut][:half] == new[cut * rb:cut * rb + half] and rows[cut][half:] == old[cut * rb + half:(cut + 1) * rb] \
       and all(rows[y] == old[y * rb:(y + 1) * rb] for y in range(cut + 1, h)):
        print("PASS tick %d: caught mid-copy in row %d, frame %d above and frame %d below, all exact" % (tick, cut, want - len(hist) + 1 + k, want - len(hist) + k)); sys.exit(0)
    if cut and all(rows[y] == old[y * rb:(y + 1) * rb] for y in range(cut, h)):
        print("PASS tick %d: caught mid-copy, rows 0-%d of frame %d and the rest of frame %d, all exact" % (tick, cut - 1, want - len(hist) + 1 + k, want - len(hist) + k)); sys.exit(0)
best = min((sum(1 for a, b in zip(fr, scr) if a != b), want - len(hist) + 1 + k) for k, fr in enumerate(hist))
print("FAIL tick %d: nearest frame %d differs in %d bytes" % (tick, best[1], best[0]))
