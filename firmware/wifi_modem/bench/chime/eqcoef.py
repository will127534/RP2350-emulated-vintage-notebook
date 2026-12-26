"""eqcoef.py [peak_hz peak_db peak_q shelf_hz shelf_db]: the speaker EQ's two filters as whole numbers (1/8192) for audio_eq_coef, and their gain at some notes"""
import sys, math, cmath
FS = 22200.0
a = [float(x) for x in sys.argv[1:]] + [480, 6, 0.9, 1200, -8][len(sys.argv) - 1:]
f0, g, q, fs_, gs = a
def peak(f0, db, q):
    A = 10 ** (db / 40); w = 2 * math.pi * f0 / FS; al = math.sin(w) / (2 * q); c = math.cos(w)
    b = [1 + al * A, -2 * c, 1 - al * A]; a = [1 + al / A, -2 * c, 1 - al / A]; return [x / a[0] for x in b], [x / a[0] for x in a]
def hshelf(f0, db, S=0.7):
    A = 10 ** (db / 40); w = 2 * math.pi * f0 / FS; c = math.cos(w); al = math.sin(w) / 2 * math.sqrt((A + 1 / A) * (1 / S - 1) + 2); s = 2 * math.sqrt(A) * al
    b = [A * ((A + 1) + (A - 1) * c + s), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - s)]
    a = [(A + 1) - (A - 1) * c + s, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - s]; return [x / a[0] for x in b], [x / a[0] for x in a]
fl = [peak(f0, g, q), hshelf(fs_, gs)]
ints = [[round(v * 8192) for v in (b[0], b[1], b[2], a[1], a[2])] for b, a in fl]
print("coefficients b0 b1 b2 a1 a2, in 1/8192:", ints)
def gain(f):
    z = cmath.exp(-2j * math.pi * f / FS); h = 1
    for b0, b1, b2, a1, a2 in ints: h *= (b0 + b1 * z + b2 * z * z) / (8192 + a1 * z + a2 * z * z)
    return 20 * math.log10(abs(h))
print("gain:", "  ".join("%d Hz %+.1f dB" % (f, gain(f)) for f in (130, 261, 348, 522, 696, 1040, 1560, 2600, 5200, 9000)))
