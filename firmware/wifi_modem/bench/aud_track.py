"""aud_track.py <recording.wav> <reference.wav> <rec second> <film second> : follow the time offset between a recording of the
notebook and the film's own sound, starting from a known pair of times. Both are high-passed at 300 Hz first (the bass
alone lines up at many offsets). Prints drift, jumps and how much of the recording matches."""
import sys, wave, numpy as np
def load(f):
    w = wave.open(f); sr = w.getframerate(); x = np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').astype(float) / 32768
    return x - x.mean(), sr
def hp(x, sr, fc=300.0):
    X = np.fft.rfft(x); f = np.fft.rfftfreq(len(x), 1 / sr); X[f < fc] = 0; X[f > 5000] = 0; return np.fft.irfft(X, len(x))
rec, sr = load(sys.argv[1]); ref, rr = load(sys.argv[2]); t0 = float(sys.argv[3]); f0 = float(sys.argv[4])
SPEED = float(sys.argv[5]) if len(sys.argv) > 5 else 1.0     # the notebook's playing speed against the file's nominal rate
t = np.arange(int(len(ref) * sr / rr / SPEED)) * rr * SPEED / sr
ref48 = hp(np.interp(t, np.arange(len(ref)), ref), sr); rech = hp(rec, sr)
Wn, step, S = 2400, 1200, 1920                               # 50 ms windows every 25 ms, search +-40 ms
def lag_at(i, guess):
    x = rech[i:i + Wn]; j0 = i + guess - S
    if j0 < 0 or j0 + Wn + 2 * S > len(ref48): return None
    y = ref48[j0:j0 + Wn + 2 * S]
    r = np.correlate(y, x, 'valid') / (np.sqrt((x ** 2).sum()) * np.sqrt(np.convolve(y ** 2, np.ones(Wn), 'valid')) + 1e-12)
    m = int(np.argmax(r)); return guess - S + m, float(r[m])
# pin the start within +-0.5 s
i0 = int(sr * t0) // step * step; x = rech[i0:i0 + 9600]; j0 = int(sr * f0 / SPEED) - 3 * sr; y = ref48[j0:j0 + 9600 + 6 * sr]
r = np.correlate(y, x, 'valid') / (np.sqrt((x ** 2).sum()) * np.sqrt(np.convolve(y ** 2, np.ones(9600), 'valid')) + 1e-12)
off = j0 + int(np.argmax(r)) - i0
print("start: recording %.2f s = film %.3f s, r %.2f" % (i0 / sr, (i0 + off) / sr * SPEED, r.max()))
out = []
for rng in (range(i0, len(rech) - Wn, step), range(i0 - step, -1, -step)):
    g = off; miss = 0
    for i in rng:
        res = lag_at(i, g)
        if res is None: continue
        lag, q = res; out.append((i / sr, lag / sr * 1000.0, q))
        if q > 0.5: g = lag; miss = 0
        else: miss += 1
out.sort(); A = np.array(out)
good = A[A[:, 2] > 0.5]
print("windows: %d, matching the film (r > 0.5): %d = %.1f %%; median r %.2f" % (len(A), len(good), 100.0 * len(good) / len(A), np.median(A[:, 2])))
sl, ic = np.polyfit(good[:, 0], good[:, 1], 1)
print("offset drifts %+.3f ms per second: the notebook plays %.3f %% %s than the file says" % (sl, abs(sl) / 10, "slower" if sl < 0 else "faster"))
res = good[:, 1] - (sl * good[:, 0] + ic)
d = np.diff(good[:, 1]) - sl * np.diff(good[:, 0])
jumps = [(good[k + 1, 0], d[k]) for k in range(len(d)) if abs(d[k]) > 3.0]
import collections
print("offset steps over 3 ms between neighbouring matched windows: %d in %.0f s; by size in ticks of 16.6 ms: %s" % (
    len(jumps), good[-1, 0] - good[0, 0], dict(sorted(collections.Counter(int(round(j[1] / 16.63)) for j in jumps).items()))))
print("offset wander around the straight line: rms %.1f ms, from %.1f to %+.1f ms" % (res.std(), res.min(), res.max()))
for tt, j in jumps[:14]: print("   %.2f s: %+.1f ms" % (tt, j))
np.save(sys.argv[1] + '.track2.npy', A)
