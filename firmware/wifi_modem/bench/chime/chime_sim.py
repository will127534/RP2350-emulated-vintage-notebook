"""chime_sim.py: the PowerBook 100's boot chime (ROM 904A98...904BDA) as the real sound chip plays it (reads the tables while the ROM filters them)
and as our firmware plays it (one snapshot of the tables every screen tick). Writes ideal.wav and ours.wav, 22257 Hz."""
import numpy as np, wave, struct
R = 22257.0; STEPS = [0x18000, 0x20000, 0x18179, 0x30000]; N_IT = 30000; GAP = 121
IT_US = 334 / 15.6672           # one pass of the filter loop on the 68HC000: about 334 clock cycles at 15.6672 MHz
def run(snapshot):
    t = np.array(([0x10] * 64 + [0x3f] * 64 + [0x01] * 64 + [0x30] * 64) * 2, dtype=np.int64)
    step = [0, 0, 0, 0]; phase = [0, 0, 0, 0]; p = 0; out = []; started = 0; snap = t.copy(); nsamp = 0; last_tick = -1
    total_us = N_IT * IT_US
    for it in range(N_IT):
        # the filter: one byte becomes the mean of itself and its neighbour
        q = (p + 1) % 512; t[q] = (t[p] + t[q]) >> 1; p = q
        if started < 4 and it % GAP == 0: step[started] = STEPS[started]; started += 1
        now = (it + 1) * IT_US
        while nsamp / R * 1e6 < now:
            if snapshot:
                tick = int(nsamp // 370)
                if tick != last_tick: snap = t.copy(); last_tick = tick
                tab = snap
            else: tab = t
            v = 0
            for c in range(4):
                phase[c] = (phase[c] + step[c]) & 0xffffffff
                v += tab[(phase[c] >> 15) & 0x1ff]
            out.append(min(v, 255) - 128); nsamp += 1
    return np.array(out, dtype=float)
ideal, ours = run(False), run(True)
for name, x in (("ideal", ideal), ("ours", ours)):
    w = wave.open(name + ".wav", "wb"); w.setnchannels(1); w.setsampwidth(2); w.setframerate(22257)
    w.writeframes(struct.pack("<%dh" % len(x), *[int(v * 200) for v in x])); w.close()
n = min(len(ideal), len(ours)); d = ours[:n] - ideal[:n]
print("length %.3f s; rms ideal %.1f ours %.1f difference %.1f (%.1f dB below the sound)" % (n / R, ideal[:n].std(), ours[:n].std(), d.std(), 20 * np.log10(ideal[:n].std() / d.std())))
for k in range(0, n - 2048, 2048):
    a, b = ideal[k:k + 2048], ours[k:k + 2048]
    fa = np.abs(np.fft.rfft((a - a.mean()) * np.hanning(2048))); top = sorted(np.argsort(fa)[-3:])
    print("%.2f s  ideal rms %5.1f mean %6.1f | ours rms %5.1f mean %6.1f | diff rms %5.1f | strongest %s" % (k / R, a.std(), a.mean(), b.std(), b.mean(), (b - a).std(), " ".join("%4.0f" % (i * R / 2048) for i in top)))
