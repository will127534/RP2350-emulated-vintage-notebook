"""truth.py: python truth.py <dump of fputest -dump> [limit]: how far our transcendental results and the PC's x87 are from the true
values (mpmath, 300 bits), in units of the last place, by instruction; only inputs inside the instruction's domain, results in the normal range.
pi is the 66-bit one of the x87 for the range reduction."""
import sys, struct
from mpmath import mp, mpf, sin, cos, tan, atan2, log, pi, floor, expm1, log1p
mp.prec = 300
PI = mpf(0xC90FDAA22168C234C) / mpf(2) ** 66
def val(w):
    m = w[0] | w[1] << 16 | w[2] << 32 | w[3] << 48; e = w[4] & 0x7fff
    if e == 0x7fff or not m >> 63: return None, 0
    v = mpf(m) * mpf(2) ** (e - 16383 - 63)
    return (-v if w[4] >> 15 else v), e
N = {0xf0: 'F2XM1', 0xf1: 'FYL2X', 0xf2: 'FPTAN', 0xf3: 'FPATAN', 0xf9: 'FYL2XP1', 0xfb: 'FSINCOS', 0xfe: 'FSIN', 0xff: 'FCOS'}
d = open(sys.argv[1], 'rb').read(); L = int(sys.argv[2]) if len(sys.argv) > 2 else 10 ** 9
st = {}; R = 2 + 324
def red(x):			# as if pi were the 66-bit one
    q = floor(x / (PI / 2) + mpf(1) / 2)
    return x - q * PI / 2, int(q) & 3
def S(r, q): return [sin(r), cos(r), -sin(r), -cos(r)][q]
for at in range(0, len(d), R):
    op, = struct.unpack_from('<H', d, at)
    if op >> 8 != 1 or op & 255 not in N: continue
    n = N[op & 255]; k = st.setdefault(n, [[0, 0., 0, 0], [0, 0., 0, 0]])
    if k[0][0] >= L: continue
    a = struct.unpack_from('<54H', d, at + 2); w = struct.unpack_from('<54H', d, at + 110); g = struct.unpack_from('<54H', d, at + 218)
    x, ex = val(a[14:19]); y, ey = val(a[19:24])
    if not ex or not ey and y is not None or w[2] & 2 & ~a[0]: continue
    if x is None or (w[2] & 0x41) or (w[2] & 0x400 and 'S' in n + 'S' and op & 255 in (0xf2, 0xfb, 0xfe, 0xff)): continue
    rc = a[0] >> 10 & 3
    two = None
    if n == 'F2XM1':
        if abs(x) >= 1: continue
        t = expm1(x * log(mpf(2)))
    elif n in ('FYL2X', 'FYL2XP1', 'FPATAN'):
        if y is None: continue
        if n == 'FPATAN': t = atan2(y, x)
        elif n == 'FYL2X':
            if x <= 0 or x == 1: continue
            t = y * (ex - 16383) if a[14] | a[15] | a[16] | a[17] & 0x7fff == 0 else y * log(x) / log(mpf(2))	# exact for a power of two
        else:
            if not mpf('-0.2928932188134524') < x < mpf('0.4142135623730950'): continue
            t = y * log1p(x) / log(mpf(2))
    else:
        r, q = red(x)
        t = tan(r) if q % 2 == 0 else -1 / tan(r)
        if n == 'FCOS': t = S(r, (q + 1) & 3)
        if n in ('FSIN', 'FSINCOS'): t = S(r, q)
        if n == 'FSINCOS': two = S(r, (q + 1) & 3)
    for i, z in enumerate((w, g)):
        res = [(14, t)] if n not in ('FPTAN', 'FSINCOS') else [(19, t)] + ([(14, two)] if two is not None else [])
        for o, tt in res:
            v, e = val(z[o:o + 5])
            if v is None or e < 3 or e > 0x7ff0 or not (mpf(2) ** -16370 < abs(tt) < mpf(2) ** 16370): continue
            if (z[2] ^ a[2]) & 0x18 & ~a[0]: continue
            u = mpf(2) ** (mp.floor(mp.log(abs(tt), 2)) - 63); err = float(abs(v - tt) / u)
            s = k[i]; s[0] += 1
            if rc == 0: s[1] = max(s[1], err)
            else: s[3] = max(s[3], err)
            # correctly rounded?
            if rc == 0: ok = err <= 0.5
            elif rc == 1: ok = v <= tt and tt - v < u * 1.0000001
            elif rc == 2: ok = v >= tt and v - tt < u * 1.0000001
            else: ok = abs(v) <= abs(tt) and err < 1.0000001
            s[2] += not ok
for n in sorted(st): print('%-8s' % n, ' | '.join('%s: %d results, worst %.4f (nearest) %.4f (other modes), not the correctly rounded one: %d' % (t, *[s[0], s[1], s[3], s[2]]) for t, s in zip(("this PC's x87", 'ours'), st[n])))
