"""aud_gaps.py <recording.wav> [threshold] : find stretches where the sound sits still (flat for 0.4 ms or more) inside music."""
import sys, wave, collections, numpy as np
w = wave.open(sys.argv[1]); sr = w.getframerate(); x = np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').astype(float) / 32768
x -= x.mean(); thr = float(sys.argv[2]) if len(sys.argv) > 2 else 0.004
d = np.abs(np.diff(x)); flat = d < thr * 0.25                # hardly moving sample to sample
# a gap: at least 0.4 ms of flat samples
runs = []; i = 0; n = len(flat)
idx = np.flatnonzero(np.diff(np.concatenate(([0], flat.view(np.int8), [0]))))
for a, b in zip(idx[::2], idx[1::2]):
    if b - a >= int(sr * 0.0004): runs.append((a, b))
# keep only gaps with real sound around them (not quiet passages)
env = np.sqrt(np.convolve(x ** 2, np.ones(int(sr * 0.05)) / int(sr * 0.05), 'same'))
runs = [(a, b) for a, b in runs if env[max(0, a - 2000)] > 0.02 or env[min(len(x) - 1, b + 2000)] > 0.02]
dur = np.array([(b - a) / sr * 1000 for a, b in runs]); st = np.array([a / sr for a, b in runs]); lvl = np.array([abs(x[a:b].mean()) for a, b in runs])
T = len(x) / sr
print("%s: %.0f s, flat stretches inside sound: %d = %.1f a second, %.1f %% of the time" % (sys.argv[1], T, len(runs), len(runs) / T, dur.sum() / 10 / T))
if len(runs):
    print("  length ms: median %.2f, 10%%..90%% %.2f..%.2f, longest %.1f; level they sit at: median %.4f (0 = silence)" % (np.median(dur), np.percentile(dur, 10), np.percentile(dur, 90), dur.max(), np.median(lvl)))
    gaps = np.diff(st) * 1000
    h = collections.Counter(int(round(g / 16.67)) for g in gaps)
    print("  time between them, in ticks of 16.67 ms: %s" % dict(sorted(h.items())[:10]))
    print("  first ones at s: %s" % ", ".join("%.3f(%.1fms)" % (s, u) for s, u in list(zip(st, dur))[:10]))
    ph = (st * 1000) % 16.6667; hh, _ = np.histogram(ph, bins=8, range=(0, 16.6667)); print("  where in a 16.67 ms cycle they start (8 bins): %s" % list(hh))
