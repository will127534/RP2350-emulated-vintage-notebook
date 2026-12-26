"""aud_gapwin.py <wav> <from s> <to s> : silent gaps of 1 ms or more inside loud sound, in a stretch of a recording."""
import sys, wave, numpy as np
w = wave.open(sys.argv[1]); sr = w.getframerate(); x = np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').astype(float) / 32768; x -= x.mean()
a, b = float(sys.argv[2]), min(float(sys.argv[3]), len(x) / sr); x = x[int(a * sr):int(b * sr)]
d = np.abs(np.diff(x)); flat = (d < 0.001) & (np.abs(x[1:]) < 0.03)
idx = np.flatnonzero(np.diff(np.concatenate(([0], flat.view(np.int8), [0]))))
env = np.sqrt(np.convolve(x ** 2, np.ones(2400) / 2400, 'same'))
g = [((p / sr + a), (q - p) / sr * 1000) for p, q in zip(idx[::2], idx[1::2])
     if q - p >= sr // 1000 and env[max(0, p - 3000)] > 0.03 and env[min(len(x) - 1, q + 3000)] > 0.03]
du = np.array([q[1] for q in g]) if g else np.array([0.0])
print("%s %.0f-%.0f s: %d silent gaps of 1 ms or more = %.2f a second; median %.1f ms, longest %.1f ms, %.2f %% of the time" % (
    sys.argv[1], a, b, len(g), len(g) / (b - a), np.median(du), du.max(), du.sum() / 10 / (b - a)))
