#!/usr/bin/env python3
"""A test film for the Bad Apple player whose sound track is known exactly: 6 s of 1 kHz sine, 6 s of 440 Hz, a 6 s sweep
from 200 Hz to 4 kHz, 2 s of silence, at 80 % of full scale; the picture stays black (320x240, 30 frames a second).
Play it on the notebook, record the output and measure it (wifi_modem/bench/aud_*.py).

    build_audio_test_media.py out.bin
"""
import math, struct, sys
RATE, PER_TICK, FT, W, H = 22255.0, 370, 2, 320, 240
segs = [("sine", 1000.0, 6), ("sine", 440.0, 6), ("sweep", (200.0, 4000.0), 6), ("silence", 0, 2)]
ticks = sum(int(s[2] * 60) for s in segs)
ticks -= ticks % FT
pcm = bytearray(); ph = 0.0
for kind, par, secs in segs:
    n = int(secs * 60) * PER_TICK
    for i in range(n):
        if kind == "sine": f = par
        elif kind == "sweep": f = par[0] * (par[1] / par[0]) ** (i / n)
        else: f = 0.0
        ph += 2 * math.pi * f / RATE
        pcm.append(128 + (int(round(102 * math.sin(ph))) if kind != "silence" else 0))
rb = W // 8
zero = b"".join(bytes([0x81, 0x00]) for _ in range(rb * H // 128))        # PackBits: 128 zero bytes, many times = no change
out = bytearray(struct.pack(">4s10H", b"BAPL", 2, W, H, rb, FT, ticks, PER_TICK, 0, ticks // FT, 0))
for t in range(ticks):
    out += pcm[t * PER_TICK:(t + 1) * PER_TICK]
    if t % FT == 0:
        out += struct.pack(">H", len(zero)) + zero
open(sys.argv[1], "wb").write(out)
print("%s: %d ticks (%.1f s), %d bytes" % (sys.argv[1], ticks, ticks / 60.15, len(out)))
