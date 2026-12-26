"""midcheck.py <file.mid> <trace of FM_TRACE> [channels, e.g. 1-10] : are the notes the chip was told to play those of the MIDI file, and at the right time?
Notes begun in the trace (key bits; F-number and block -> half tone) against the file's notes; the pitch may differ by whole octaves (patch maps move some)."""
import math, struct, sys
d = open(sys.argv[1], 'rb').read(); a_, b_ = map(int, (sys.argv[3] if len(sys.argv) > 3 else '1-16').split('-')); div = d[12] << 8 | d[13]
p = 14; ev = []; tempo = []
while p < len(d):
    q = p + 8; e = q + struct.unpack('>I', d[p + 4:q])[0]; t = st = 0
    while q < e:
        v = 0
        while 1:
            x = d[q]; q += 1; v = v << 7 | x & 127
            if x < 128: break
        t += v
        if d[q] & 128: st = d[q]; q += 1
        if st == 255:
            if d[q] == 0x51: tempo.append((t, d[q + 2] << 16 | d[q + 3] << 8 | d[q + 4]))
            q += 2 + d[q + 1]
        elif st in (0xf0, 0xf7): q += 1 + d[q]
        else:
            if st >> 4 == 9 and d[q + 1] and a_ <= (st & 15) + 1 <= b_: ev.append((t, (st & 15) + 1, d[q]))
            q += 1 if st >> 4 in (12, 13) else 2
    p = e
def sec(t):
    s = 0; l = 0; u = 500000
    for x, n in sorted(tempo):
        if x >= t: break
        s += (x - l) * u / div / 1e6; l = x; u = n
    return s + (t - l) * u / div / 1e6
mel = sorted((sec(t), n) for t, c, n in ev if c not in (10, 16)); drum = sorted(sec(t) for t, c, n in ev if c in (10, 16))
w = open(sys.argv[2], 'rb').read(); r = [0] * 256; on = []; hit = []
for i in range(0, len(w) - 7, 8):
    t, x = struct.unpack('<II', w[i:i + 8]); g, v = x >> 8, x & 255; o = r[g]; r[g] = v
    if 0xb0 <= g <= 0xb8 and v & ~o & 32:
        f = (r[g - 16] | (v & 3) << 8) * 49716 / 2 ** (20 - (v >> 2 & 7)); on.append((t / 1e6, 69 + 12 * math.log2(f / 440) if f else 0))
    if g == 0xbd and v & 32 and v & ~o & 31: hit.append(t / 1e6)
t0 = min([on[0][0] - mel[0][0]] + ([hit[0] - drum[0]] if hit else []))
# where the file begins, and how fast it goes: the straight line time = z + (1 + r) * file with the most notes within 12 ms
import bisect
mt = [x[0] for x in mel]
def near(t, n):
    i = bisect.bisect_left(mt, t - .1); b = None
    while i < len(mel) and mt[i] < t + .1:
        if abs((n - mel[i][1] + 6) % 12 - 6) < .35 and (b is None or abs(mt[i] - t) < abs(b[0] - t)): b = mel[i]
        i += 1
    return b
def score(z, r, w, k=None):
    x = [(t, n, near((t - z) / (1 + r), n)) for t, n in on[:k]]; x = [(t, n, m) for t, n, m in x if m and abs((t - z) / (1 + r) - m[0]) < w]
    return x
def line(z):		# a straight line through what fits, over more and more of the piece
    r = 0
    for k in (60, 120, 250, 500, 1000, 2000, 9999):
        x = score(z, r, .03, k)
        if len(x) < 20: return 0, z, 0
        a = sum(m[0] for t, n, m in x) / len(x); b = sum(t for t, n, m in x) / len(x)
        r = sum((t - b) * (m[0] - a) for t, n, m in x) / sum((m[0] - a) ** 2 for t, n, m in x) - 1; z = b - (1 + r) * a
    return len(score(z, r, .05)), z, r
ok, z, r = max(line(t0 + i / 50) for i in range(-15, 16))		# the beat repeats: several beginnings look right at first
x = score(z, r, .05); ok = len(x); late = [(t - z) / (1 + r) - m[0] for t, n, m in x]; off = [(n - m[1] + 6) % 12 - 6 for t, n, m in x]
end = (max(v[0] for v in on) - z) / (1 + r) + .05; dn = sum(1 for t in hit if any(abs((t - z) / (1 + r) - v) < .05 for v in drum)); m = [v for v in mel if v[0] <= end]
print('%s, channels %d-%d, %.0f s: %d notes in the file, %d begun on the chip, %d of these (%.1f %%) are notes of the file, within 50 ms and a third of a half tone' % (sys.argv[1], a_, b_, end, len(m), len(on), ok, 100 * ok / len(on)))
if late: print('  time against the file: spread %.1f ms rms, the piece takes %+.2f %% longer than the file says; pitch %.1f cents in the mean' % (1000 * math.sqrt(sum(x * x for x in late) / ok), 100 * r, 100 * sum(off) / ok))
print('  drums: %d strokes on the chip, %d at a drum note of the file (%d there)' % (len(hit), dn, sum(1 for x in drum if x <= end)))
