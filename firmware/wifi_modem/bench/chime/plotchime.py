"""plotchime.py <new recording.wav> <out.png>: the chime as the real chip plays it (simulated) against microphone recordings of the notebook"""
import sys, wave, struct, numpy as np
import matplotlib; matplotlib.use("Agg")
import matplotlib.pyplot as plt
def load(f):
    w = wave.open(f); n = w.getnframes(); return np.array(struct.unpack("<%dh" % n, w.readframes(n)), dtype=float), w.getframerate()
def start(x, r):
    hop = r // 200; lv = np.array([x[i:i + hop].std() for i in range(0, len(x) - hop, hop)]); floor = np.median(lv)
    i = 9 * 200                                     # the chime comes about 9.5 s after the reset: skip room noises before
    while not (lv[i] > 5 * floor and lv[i + 4] > 5 * floor and lv[i + 8] > 5 * floor): i += 1
    return i * hop
def env(x, r):
    hop = int(r * 0.005); return np.arange(0, len(x) - hop, hop) / r, np.array([np.abs(x[i:i + hop]).max() for i in range(0, len(x) - hop, hop)])
idl, ri = load("ideal.wav"); idl = idl - np.convolve(idl, np.ones(800) / 800, mode="same")     # the chip's output without its level, as a speaker gets it
rows = [("Target: the PowerBook 100's chime as its sound chip plays it (simulated from the ROM's routine)", idl / np.abs(idl).max(), ri, 0, "#2a78d6")]
for f, name, col in (("chime3.wav", "Notebook, microphone, before: the output ran dry 70 ms in (a 30 ms hole)", "#d95926"), (sys.argv[1], "Notebook, microphone, now (card work held back during the chime, speaker EQ on)", "#1baa5a")):
    x, r = load(f); s = start(x, r); seg = x[s - int(0.05 * r):s + int(0.85 * r)]; seg = seg - seg.mean()
    rows.append((name, seg / np.abs(seg).max(), r, 0.05, col))
fig, ax = plt.subplots(len(rows), 1, figsize=(11, 7.5), sharex=True)
for a, (name, x, r, lead, col) in zip(ax, rows):
    t = np.arange(len(x)) / r - lead
    a.plot(t, x, color=col, linewidth=0.5)
    te, e = env(x, r); a.plot(te - lead, e, color="#222222", linewidth=1.0); a.plot(te - lead, -e, color="#222222", linewidth=1.0)
    a.set_title(name, loc="left", fontsize=10); a.set_ylim(-1.1, 1.1); a.set_yticks([]); a.grid(axis="x", color="#dddddd", linewidth=0.6)
    for sp in ("top", "right", "left"): a.spines[sp].set_visible(False)
ax[-1].set_xlim(-0.05, 0.85); ax[-1].set_xlabel("seconds from the start of the chime (each trace scaled to its own peak; black line: its outline)")
fig.tight_layout(); fig.savefig(sys.argv[2], dpi=110)
