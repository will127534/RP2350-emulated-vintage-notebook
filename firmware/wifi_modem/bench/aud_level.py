"""aud_level.py <wav>... : level of a mono 16-bit recording: RMS and peak in dBFS, DC, and the strongest tones."""
import sys, wave, numpy as np
for f in sys.argv[1:]:
    w = wave.open(f); sr = w.getframerate(); x = np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').astype(float) / 32768
    x0 = x - x.mean()
    sp = np.abs(np.fft.rfft(x0 * np.hanning(len(x0)))); fr = np.fft.rfftfreq(len(x0), 1 / sr)
    top = sorted(((sp[i], fr[i]) for i in np.argsort(sp)[-400:]), reverse=True)
    peaks = []
    for a, q in top:
        if all(abs(q - p) > 30 for p in peaks): peaks.append(q)
        if len(peaks) == 5: break
    print("%s: %.1f s at %d Hz, rms %.1f dBFS, peak %.1f dBFS, dc %.4f, clipped %d, strongest tones %s Hz" % (
        f.split('/')[-1].split('\\')[-1], len(x) / sr, sr, 20 * np.log10(np.sqrt((x0 ** 2).mean()) + 1e-9), 20 * np.log10(np.abs(x).max() + 1e-9), x.mean(),
        int((np.abs(x) > 0.999).sum()), [int(p) for p in peaks]))
