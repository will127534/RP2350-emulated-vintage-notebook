"""wavcheck.py <file.wav> [gap ms, default 60] [level, default 200] : the sounds in a WAV file (16 bits, mono): where, how long, how loud, the strongest
tones, clipped samples, the largest jump from one sample to the next. A sound ends after `gap' ms below `level'. Plain Python."""
import cmath, math, struct, sys, wave
w = wave.open(sys.argv[1]); R = w.getframerate(); n = w.getnframes(); d = struct.unpack('<%dh' % n, w.readframes(n))
gap = float(sys.argv[2]) if len(sys.argv) > 2 else 60; lev = int(sys.argv[3]) if len(sys.argv) > 3 else 200
def fft(a):
    n = len(a)
    if n == 1: return a
    e, o = fft(a[::2]), fft(a[1::2]); t = [cmath.exp(-2j * math.pi * k / n) * o[k] for k in range(n // 2)]
    return [e[k] + t[k] for k in range(n // 2)] + [e[k] - t[k] for k in range(n // 2)]
def tones(x):
    N = 1 << min(14, int(math.log2(max(2, len(x))))); a = max(range(0, len(x) - N + 1, max(1, N // 2)), key=lambda i: sum(v * v for v in x[i:i + N])); x = x[a:a + N]
    m = sum(x) / N; s = [abs(v) for v in fft([(v - m) * (0.5 - 0.5 * math.cos(2 * math.pi * i / N)) for i, v in enumerate(x)])[:N // 2]]; r = []
    for _ in range(4):
        k = max(range(1, N // 2), key=lambda i: s[i]); r.append((k * R / N, s[k] * 4 / N))
        for i in range(max(0, k - 4), min(N // 2, k + 5)): s[i] = 0
    return ', '.join('%.0f Hz (%.0f)' % t for t in r), R / N
print('%s: %.3f s at %d Hz, mean %.1f, peak %d' % (sys.argv[1], n / R, R, sum(d) / max(1, n), max(map(abs, d), default=0)))
i = 0; g = int(gap * R / 1000)
while i < n:
    if abs(d[i]) <= lev: i += 1; continue
    a = last = i
    while i < n and i - last <= g:
        if abs(d[i]) > lev: last = i
        i += 1
    x = d[a:last + 1]
    if len(x) < 8: continue
    t, res = tones(x)
    hold = m = 0
    for j in range(1, len(x)): hold = hold + 1 if x[j] == x[j - 1] else 0; m = max(m, hold)
    print('  %8.3f s, %7.3f s long: rms %5.0f, %6d .. %5d, clipped %d, largest step %d, longest standstill %d samples; tones %s +/- %.0f' % (a / R, len(x) / R, math.sqrt(sum(v * v for v in x) / len(x)),
        min(x), max(x), sum(abs(v) >= 32767 for v in x), max(abs(x[j] - x[j - 1]) for j in range(1, len(x))), m, t, res))
