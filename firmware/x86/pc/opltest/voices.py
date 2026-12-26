"""voices.py <file.wav> [seconds from] [picture.pgm] : is it music? For each second: level, how many tones at once (peaks within 30 dB of the strongest, by an FFT of
0.18 s), how many of them were not there in the second before. The picture: spectrum over time, 0 to 5.5 kHz upwards, one column a 23rd of a second. Plain Python."""
import cmath, math, struct, sys, wave
w = wave.open(sys.argv[1]); R = w.getframerate(); n = w.getnframes(); d = struct.unpack('<%dh' % n, w.readframes(n)); s0 = float(sys.argv[2]) if len(sys.argv) > 2 else 0
N = 4096; W = [0.5 - 0.5 * math.cos(2 * math.pi * i / N) for i in range(N)]; T = [cmath.exp(-2j * math.pi * k / N) for k in range(N // 2)]
def fft(a, s=1):
    n = len(a)
    if n == 1: return a
    e, o = fft(a[::2], 2 * s), fft(a[1::2], 2 * s); t = [T[k * s] * o[k] for k in range(n // 2)]
    return [e[k] + t[k] for k in range(n // 2)] + [e[k] - t[k] for k in range(n // 2)]
def spec(i): return [abs(v) for v in fft([d[i + k] * W[k] for k in range(N)])[:N // 2]]
def tones(s):
    m = max(s); return {k for k in range(8, N // 2 - 1) if s[k] > m / 32 and s[k] > s[k - 1] and s[k] >= s[k + 1] and s[k] > 4 * N}
last = set(); tot = []; all_ = set()
print('%s: %.1f s, peak %d, mean %.1f, at the limit of 28000: %d samples' % (sys.argv[1], n / R, max(map(abs, d)), sum(d) / n, sum(abs(v) >= 28000 for v in d)))
for t in range(int(s0), int(n / R) - 1):
    a = int((t + .4) * R); t1 = tones(spec(a)); r = math.sqrt(sum(v * v for v in d[t * R:(t + 1) * R]) / R)
    new = [k for k in t1 if not any(abs(k - j) < 2 for j in last)]; last = t1; tot.append(len(t1)); all_ |= {round(12 * math.log2(k * R / N / 440)) for k in t1}
    if t < s0 + 12: print('  %3d s: rms %5.0f, %2d tones, %2d new: %s Hz' % (t, r, len(t1), len(new), ' '.join('%.0f' % (k * R / N) for k in sorted(t1)[:14])))
if tot: print('  in the mean %.1f tones at once; %d different half tones in all' % (sum(tot) / len(tot), len(all_)))
if len(sys.argv) > 3:
    c = []; q = R // 23
    for x in range(700):
        a = int(s0 * R) + x * q
        if a + N > n: break
        s = spec(a); c.append([min(255, max(0, int(255 - 3.2 * (20 * math.log10(s[2 * k] + s[2 * k + 1] + 1) - 70)))) for k in range(N // 8)])
    open(sys.argv[3], 'wb').write(b'P5 %d %d 255\n' % (len(c), N // 8) + bytes(c[x][y] for y in range(N // 8 - 1, -1, -1) for x in range(len(c))))
