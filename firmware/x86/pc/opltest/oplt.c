/* oplt.c : the AdLib's chip alone (../opl2.c, ../adlib.c), without a PC. Every line says ok or BAD; the last one counts.
 *   oplt            all tests; WAV files t_*.wav of what was measured
 *   oplt play <trace of FM_TRACE> <out.wav>     what a program wrote, played; and again by the slow model, with the difference
 * The slow model (ref_*) is the chip as its documents and measurements of it describe it, one sample at a time at its own rate, all in whole steps:
 * the counter that drives the envelopes, the eight-step patterns, one's complement negatives. Written for this test, shares only the two tables. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "../opl2.c"
#include "../adlib.c"
machine M;
static uint64_t clk_us;
static uint64_t now_fn(void) { return clk_us; }
static int bad, done;
static void say(int ok, const char *f, ...)
{
	va_list a; va_start(a, f); printf("%s ", ok ? "ok " : "BAD"); vprintf(f, a); printf("\n"); va_end(a);
	done++; bad += !ok;
}
#define FS 22200.3
#define NAT (3579545.0 / 72)

/* ---- the slow model */
static struct { u8 r[256]; u32 cnt, noise; struct { u32 ph; int env, st, key, out, prev; } o[18]; } R;
static const int ref_slot[18] = { 0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 16, 17, 18, 19, 20, 21 };
static int ref_wave(int f, int i, int att)
{
	int neg = 0, l;
	i &= 1023;
	switch (f) {
	case 0: neg = i >> 9; break;
	case 1: if (i & 512) return 0; break;
	case 3: if (i & 256) return 0; break;
	}
	l = logsin[i & 256 ? ~i & 255 : i & 255] + (att << 3);
	l = l >> 8 > 12 ? 0 : expo[l & 255] >> (l >> 8);
	return neg ? ~l : l;
}
static int ref_sample(void)
{
	static const u8 pat[4][8] = { { 0,1,0,1,0,1,0,1 }, { 0,1,0,1,1,1,0,1 }, { 0,1,1,1,0,1,1,1 }, { 0,1,1,1,1,1,1,1 } };
	int att[18], out = 0, rh = R.r[0xbd] >> 5 & 1;
	int tp = R.cnt / 64 % 210, tr = (tp < 105 ? tp : 210 - tp) >> (R.r[0xbd] & 0x80 ? 2 : 4), vp = R.cnt / 1024 % 8;
	for (int i = 0; i < 18; i++) {
		int s = ref_slot[i], c = i / 6 * 3 + i % 3, a = R.r[0x20 + s], fn = R.r[0xa0 + c] | (R.r[0xb0 + c] & 3) << 8, bl = R.r[0xb0 + c] >> 2 & 7;
		int kc = bl * 2 + (fn >> (R.r[8] & 0x40 ? 8 : 9) & 1);
		int key = R.r[0xb0 + c] >> 5 & 1;
		if (rh && i >= 12) key |= R.r[0xbd] >> (i == 12 || i == 15 ? 4 : i == 16 ? 3 : i == 14 ? 2 : i == 17 ? 1 : 0) & 1;
		if (key && !R.o[i].key) { R.o[i].st = 1; R.o[i].ph = 0; }
		if (!key && R.o[i].key) R.o[i].st = 4;
		R.o[i].key = key;
		int st = R.o[i].st, r = st == 1 ? R.r[0x60 + s] >> 4 : st == 2 ? R.r[0x60 + s] & 15 : st == 4 || (st == 3 && !(a & 32)) ? R.r[0x80 + s] & 15 : 0;
		if (r) {
			r = r * 4 + (a & 16 ? kc : kc >> 2); if (r > 63) r = 63;
			int hi = r >> 2, lo = r & 3, inc = 0;
			if (hi < 12) { if (!(R.cnt & ((1 << (12 - hi)) - 1))) inc = pat[lo][R.cnt >> (12 - hi) & 7]; }
			else if (hi == 15) inc = 4;
			else inc = hi == 12 ? pat[lo][R.cnt & 7] : (1 + (0xeeaa8800u >> (lo * 8 + (R.cnt & 7)) & 1)) << (hi - 13);
			if (st == 1) { if (hi == 15) R.o[i].env = 0; else if (inc) R.o[i].env += ~R.o[i].env * inc >> 3; if (R.o[i].env <= 0) { R.o[i].env = 0; R.o[i].st = 2; } }
			else { R.o[i].env += inc; if (R.o[i].env > 511) R.o[i].env = 511; }
		}
		int sl = R.r[0x80 + s] >> 4; sl = sl == 15 ? 31 * 16 : sl * 16;
		if (R.o[i].st == 2 && R.o[i].env >= sl) R.o[i].st = 3;
		int k = ksl_tab[fn >> 6] * 4 - (8 - bl) * 32, ks = R.r[0x40 + s] >> 6;
		att[i] = R.o[i].env + (R.r[0x40 + s] & 63) * 4 + (k > 0 && ks ? k >> (ks == 1 ? 1 : ks == 2 ? 2 : 0) : 0) + (a & 128 ? tr : 0);
		if (att[i] > 511) att[i] = 511;
		if (a & 64) {
			int d = fn >> 7;
			if (!(vp & 3)) d = 0; else if (vp & 1) d >>= 1;
			if (!(R.r[0xbd] & 64)) d >>= 1;
			fn += vp & 4 ? -d : d;
		}
		R.o[i].out = R.o[i].ph >> 9 & 1023;		/* the place before this sample's step */
		R.o[i].ph += (fn << bl >> 1) * mul_tab[a & 15] >> 1;
	}
	static int hist[9][2];
	int n = R.noise & 1; R.noise = R.noise >> 1 | ((R.noise ^ R.noise >> 14) & 1) << 22;
	int wse = R.r[1] & 32;
	#define WF(i) (wse ? R.r[0xe0 + ref_slot[i]] & 3 : 0)
	for (int c = 0; c < 9; c++) {
		int m = c / 3 * 6 + c % 3, k = m + 3, fb = R.r[0xc0 + c] >> 1 & 7, con = R.r[0xc0 + c] & 1;
		if (rh && c >= 7) {
			int h = R.o[13].out, t = R.o[17].out, x = ((h >> 2 ^ h >> 7) | (h >> 3 ^ t >> 5) | (t >> 3 ^ t >> 5)) & 1, b8 = h >> 8 & 1;
			if (c == 7) out += 2 * (ref_wave(WF(13), x << 9 | (x ^ n ? 0xd0 : 0x34), att[13]) + ref_wave(WF(16), b8 << 9 | (b8 ^ n) << 8, att[16]));
			else out += 2 * (ref_wave(WF(14), R.o[14].out, att[14]) + ref_wave(WF(17), x << 9 | 0x80, att[17]));
			continue;
		}
		int a = ref_wave(WF(m), R.o[m].out + (fb ? (hist[c][0] + hist[c][1]) >> (9 - fb) : 0), att[m]);
		hist[c][0] = hist[c][1]; hist[c][1] = a;
		int b = ref_wave(WF(k), R.o[k].out + (con ? 0 : a), att[k]);
		out += rh && c == 6 ? 2 * b : con ? a + b : b;
	}
	R.cnt++;
	return out;
}
static void ref_init(void) { memset(&R, 0, sizeof R); R.noise = 1; for (int i = 0; i < 18; i++) R.o[i].env = 511; }

/* ---- making and measuring sound */
static float buf[1 << 22]; static int nb;
static void w(int r, int v) { opl_write(r, v); adlib_write(0x388, r); adlib_write(0x389, v); R.r[r] = v; }
static void clear(void) { clk_us += 100000; adlib_reset(); adlib_init(22200300); ref_init(); Q.r = Q.w; have = AL.want; C.on = 0; memset(C.x, 0, sizeof C.x); nb = 0; }
static void make(double s)		/* through adlib_mix, as the player asks for it: 256 at a time, the time of the block gone by */
{
	for (int n = s * FS; n > 0; n -= 256) {
		int32_t b[256] = { 0 };
		adlib_mix(b, 256, (u32)clk_us);
		clk_us += 256 * 1e6 / FS;
		for (int i = 0; i < 256; i++) buf[nb++] = b[i];
	}
}
static void wav(const char *n, int rate)
{
	u32 b = nb * 2, h[11] = { 0x46464952, 36 + b, 0x45564157, 0x20746d66, 16, 0x00010001, rate, rate * 2, 0x00100002, 0x61746164, b };
	FILE *f = fopen(n, "wb"); fwrite(h, 4, 11, f);
	for (int i = 0; i < nb; i++) { int16_t s = buf[i] > 32767 ? 32767 : buf[i] < -32768 ? -32768 : buf[i]; fwrite(&s, 2, 1, f); }
	fclose(f);
}
static void voice(int c, int m, int a, int alg, int f, int b)	/* operator settings: 20 40 60 80 E0 */
{
	static const u8 on[2][5] = { { 0x21, 0, 0xf0, 0x00, 0 }, { 0x21, 0, 0xf0, 0x0f, 0 } };
	for (int i = 0; i < 2; i++) { int s = slot[c] + 3 * i; const u8 *p = on[i]; w(0x20 + s, p[0]); w(0x40 + s, i ? a : m); w(0x60 + s, p[2]); w(0x80 + s, p[3]); w(0xe0 + s, p[4]); }
	w(0xc0 + c, alg); w(0xa0 + c, f & 255); w(0xb0 + c, 0x20 | b << 2 | f >> 8);
}
static void fft(double *re, double *im, int n)
{
	for (int i = 1, j = 0; i < n; i++) { int b = n >> 1; for (; j & b; b >>= 1) j ^= b; j |= b; if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; } }
	for (int l = 2; l <= n; l <<= 1) for (int k = 0; k < l / 2; k++) {
		double c = cos(2 * M_PI * k / l), s = -sin(2 * M_PI * k / l);
		for (int i = k; i < n; i += l) { int j = i + l / 2; double a = re[j] * c - im[j] * s, b = re[j] * s + im[j] * c; re[j] = re[i] - a; im[j] = im[i] - b; re[i] += a; im[i] += b; }
	}
}
static double spec[1 << 16];
static void spectrum(const float *x, int len, int n)	/* power, Hann window over len, zeros behind */
{
	static double re[1 << 17], im[1 << 17];
	for (int i = 0; i < n; i++) re[i] = i < len ? x[i] * (0.5 - 0.5 * cos(2 * M_PI * i / len)) : 0, im[i] = 0;
	fft(re, im, n);
	for (int i = 0; i < n / 2; i++) spec[i] = re[i] * re[i] + im[i] * im[i];
}
static double strongest(int n, double fs)
{
	int k = 2; for (int i = 2; i < n / 2 - 1; i++) if (spec[i] > spec[k]) k = i;
	double a = log(spec[k - 1] + 1e-9), b = log(spec[k]), c = log(spec[k + 1] + 1e-9);
	return (k + 0.5 * (a - c) / (a - 2 * b + c)) * fs / n;
}
static double rms(int a, int n) { double s = 0, m = 0; for (int i = a; i < a + n; i++) m += buf[i]; m /= n; for (int i = a; i < a + n; i++) s += (buf[i] - m) * (buf[i] - m); return sqrt(s / n); }

static void t_freq(void)
{
	static const int f[][3] = { { 577, 4, 1 }, { 345, 4, 1 }, { 686, 1, 1 }, { 1023, 0, 0 }, { 1023, 7, 1 }, { 389, 5, 3 }, { 512, 3, 15 }, { 600, 4, 11 }, { 820, 6, 0 }, { 17, 5, 1 }, { 700, 2, 7 }, { 959, 5, 2 } };
	static const double mult[16] = { .5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15 };
	double worst = 0;
	for (unsigned i = 0; i < sizeof f / sizeof *f; i++) {
		clear(); w(1, 0x20); voice(0, 63, 0, 1, f[i][0], f[i][1]); w(0x23, 0x20 | f[i][2]);
		make(3.2); spectrum(buf + 2000, 65536, 65536);
		double want = f[i][0] * NAT / (1 << (20 - f[i][1])) * mult[f[i][2]], got = strongest(65536, FS), cent = 1200 * log2(got / want);
		if (fabs(cent) > worst) worst = fabs(cent);
		say(fabs(cent) < .5 + 1200 * log2(1 + 1 / (.5 * (f[i][0] << f[i][1]) * mult[f[i][2]])), "note F-number %4d block %d factor %4.1f: formula %8.2f Hz, FFT %8.2f Hz, %+.2f cents", f[i][0], f[i][1], mult[f[i][2]], want, got, cent);
		if (!i) wav("t_a440.wav", 22200);
	}
}
static double level_db(void) { make(0.3); return 20 * log10(rms(2048, 4096) + 1e-9); }
static void t_level(void)
{
	double z, e = 0; clear(); voice(0, 63, 0, 1, 577, 4); z = level_db();
	say(fabs(z - 20 * log10(4084 / sqrt(2))) < 0.1, "one channel at its loudest: %.0f rms, a sine of %.0f", pow(10, z / 20), pow(10, z / 20) * sqrt(2));
	for (int t = 1; t < 33; t++) { clear(); voice(0, 63, t, 1, 577, 4); double d = fabs(level_db() - z + 0.75 * t); if (d > e) e = d; }
	say(e < 0.5, "total level 1 to 32: 0.75 dB a step, worst error %.2f dB", e);
	/* the data sheet's table for 3 dB an octave, F-number's top 4 bits 15, 8, 1, by octave */
	static const double ksl[3][8] = { { 0, 3, 6, 9, 12, 15, 18, 21 }, { 0, 0, 3, 6, 9, 12, 15, 18 }, { 0, 0, 0, 0, 0, 3, 6, 9 } };
	static const int top[3] = { 15, 8, 1 };
	e = 0;
	for (int k = 1; k < 4; k++) for (int j = 0; j < 3; j++) for (int b = 2; b < 8; b++) {
		int f = top[j] << 6 | 5;
		if (f * NAT / (1 << (20 - b)) > 9000 || f * NAT / (1 << (20 - b)) < 100) continue;
		if (ksl[j][b] * (k == 1 ? 1 : k == 2 ? .5 : 2) > 25) continue;		/* fainter than that the steps of the samples show */
		clear(); voice(0, 63, 0, 1, f, b); double a = level_db(); clear(); voice(0, 63, k << 6, 1, f, b); double d = a - level_db() - ksl[j][b] * (k == 1 ? 1 : k == 2 ? .5 : 2);
		if (fabs(d) > fabs(e)) e = d;
	}
	say(fabs(e) < 0.5, "key scaling of the level against the data sheet's table, 3, 1.5 and 6 dB an octave: worst error %.2f dB", e);
}
/* time for the level to go between 10 % and 90 % of the loudest, from the sound: the peaks of a 1550 Hz tone (above the player's half rate / 7) */
static double crossing(double from, double to)
{
	double a = -1; int per = 14, up = to > from;
	static float env[1 << 22]; int n = nb - per, s = 0;
	for (int i = 0; i < n; i++) { float m = 0; for (int j = 0; j < per; j++) { float v = fabsf(buf[i + j]); if (v > m) m = v; } env[i] = m; }
	if (!up) while (s < n && env[s] < from * 1.05) s++;
	for (int i = s; i < n; i++) {
		if (a < 0 && (up ? env[i] >= from : env[i] <= from)) a = i;
		if (a >= 0 && (up ? env[i] >= to : env[i] <= to)) return (i - a) / FS * 1000;
	}
	return -1;
}
static void t_env(void)
{
	/* YM3812 application manual, table of the 10 % - 90 % times of rates 4 to 7 (4 RATE + key scale), ms at a clock of 3.6 MHz; each 4 rates half as long */
	static const double dec[4] = { 8212.48, 6574.08, 5509.12, 4730.88 }, att[4] = { 1482.75, 1155.07, 991.23, 868.35 };
	int f = 1023, b = 5; double wd = 0, wa = 0;		/* key code 11: with KSR 11 more, without 2 */
	for (int r = 1; r < 12; r++) for (int ksr = 0; ksr < 2; ksr++) {
		int rt = 4 * r + (ksr ? 11 : 2); double k = 3600000 / 3579545.0 / (1 << ((rt >> 2) - 1)), d = dec[rt & 3] * k, a = att[rt & 3] * k;
		if (d < 12 || rt > 52) continue;
		clear(); voice(0, 63, 0, 1, f, b); w(0x23, 0x21 | ksr << 4); w(0x63, 0xf0 | r); w(0x83, 0xf0); make(d * 6.5 / 1000 + .1);
		double g = crossing(4084 * .9, 4084 * .1), e = g / d - 1; if (fabs(e) > fabs(wd)) wd = e;
		printf("    rate %2d: decay  10-90 %% %8.1f ms, manual %8.1f (%+.1f %%)", rt, g, d, e * 100);
		if (r == 5 && !ksr) wav("t_decay.wav", 22200);
		if (a > 8) {
			clear(); voice(0, 63, 0, 1, f, b); w(0xb0, b << 2 | 3); w(0x83, 0x0f); make(.05); w(0x23, 0x21 | ksr << 4); w(0x63, r << 4); nb = 0; w(0xb0, 0x20 | b << 2 | 3); make(a * 4 / 1000 + .1);
			g = crossing(4084 * .1, 4084 * .9); e = g / a - 1; if (fabs(e) > fabs(wa)) wa = e;
			printf(";  attack %7.1f ms, manual %7.1f (%+.1f %%)", g, a, e * 100);
			if (r == 3 && !ksr) wav("t_attack.wav", 22200);
		}
		printf("\n");
	}
	say(fabs(wd) < 0.06, "decay times, worst %+.1f %%", wd * 100); say(fabs(wa) < 0.12, "attack times, worst %+.1f %%", wa * 100);
	/* percussive sound (hold bit 0): decays to the sustain level, goes on with the release rate; held: stays there; key off: release */
	clear(); voice(0, 63, 0, 1, f, b); w(0x63, 0xf8); w(0x83, 0x35); w(0x23, 0x21); make(.5); double h1 = rms(6000, 1000), h2 = rms(10000, 1000);
	say(fabs(20 * log10(h1 / 4084 * sqrt(2)) + 9) < .3 && fabs(h1 - h2) < 1, "held at the sustain level: %.2f dB (9 set)", 20 * log10(h1 / 4084 * sqrt(2)));
	w(0x23, 0x01); make(1); say(rms(nb - 1000, 1000) < h1 * .2, "hold bit off while the key is down: goes on falling, %.0f after 1 s", rms(nb - 1000, 1000));
	clear(); voice(0, 63, 0, 1, f, b); make(.2); w(0xb0, b << 2 | 3); w(0x83, 0x07); w(0x80, 0x07); make(.6); say(rms(nb - 1000, 1000) < 2 && !C.on, "key off: released, chip at rest (%d channels)", opl_voices());
}
static void t_lfo(void)
{
	for (int deep = 0; deep < 2; deep++) {
		clear(); w(0xbd, deep << 7); voice(0, 63, 0, 1, 1023, 5); w(0x23, 0xa1); make(3);
		double lo = 1e9, hi = 0; int per = 0, up = 1; double last = -1, sum = 0;
		for (int i = 2000; i + 300 < nb; i += 143) { double v = rms(i, 143); if (v < lo) lo = v; if (v > hi) hi = v; }
		for (int i = 2000; i + 300 < nb; i += 143) { double v = rms(i, 143), m = (lo + hi) / 2; if (up && v < m) { up = 0; if (last >= 0) { sum += i - last; per++; } last = i; } else if (v > m) up = 1; }
		double d = 20 * log10(hi / lo), f = FS * per / sum;
		say(fabs(d - (deep ? 4.875 : 1.125)) < .25 && fabs(f - 3.7) < .06, "tremolo %s: %.2f dB (data sheet %s), %.2f Hz (3.7)", deep ? "deep" : "flat", d, deep ? "4.8" : "1", f);
		clear(); w(0xbd, deep << 6); voice(0, 63, 0, 1, 1023, 5); w(0x23, 0x61); make(3); if (deep) wav("t_vibrato.wav", 22200);
		double a = 1e9, z = 0; up = 1; per = 0; sum = 0; last = -1; static double fr[4096]; int k = 0;	/* mean of 60 periods' length at a time */
		double x0 = -1; int c = 0; for (int i = 2001; i < nb; i++) if (buf[i - 1] < 0 && buf[i] >= 0) { double x = i - buf[i] / (buf[i] - buf[i - 1]); if (x0 < 0) x0 = x; else if (++c == 16) { fr[k++] = 16 * FS / (x - x0); x0 = x; c = 0; } }
		for (int i = 0; i < k; i++) { if (fr[i] < a) a = fr[i]; if (fr[i] > z) z = fr[i]; }
		double t = 2000 / FS; for (int i = 0; i < k; i++) { t += 16 / fr[i]; if (up && fr[i] < (a + z) / 2 - (z - a) / 8) { up = 0; if (last >= 0) { sum += t - last; per++; } last = t; } else if (fr[i] > (a + z) / 2 + (z - a) / 8) up = 1; }
		double cents = 600 * log2(z / a);
		say(fabs(cents - (deep ? 12 : 5)) < 2.6 && fabs(per / sum - 6.07) < .1, "vibrato %s: +/- %.1f cents (data sheet %s), %.2f Hz (6.1)", deep ? "deep" : "flat", cents, deep ? "14 at most" : "7 at most", per / sum);
	}
}
static u8 rd(void) { return adlib_read(0x388); }
static void a(int r, int v) { adlib_write(0x388, r); clk_us += 1; adlib_write(0x389, v); clk_us += 1; }
static void t_timers(void)
{
	clear(); int t1, t2;
	a(4, 0x60); a(4, 0x80); t1 = rd(); a(2, 0xff); a(4, 0x21); clk_us += 25; t2 = rd(); a(4, 0x60); a(4, 0x80);
	say((t1 & 0xe0) == 0 && (t2 & 0xe0) == 0xc0, "MSADLIB.DRV's test (init.c, BoardInstalled), 25 us: %02x, %02x", t1, t2);
	a(4, 0x60); a(4, 0x80); t1 = rd(); a(2, 0xff); a(4, 0x21); for (int i = 0; i < 120; i++) { t2 = rd(); if (i % 5 == 0) clk_us++; } t2 = rd(); a(4, 0x60); a(4, 0x80); int t3 = rd();
	say((t1 & 0xe0) == 0 && (t2 & 0xe0) == 0xc0 && !(t3 & 0xe0), "games' test, 120 status reads in 24 us: %02x, %02x, after reset %02x", t1, t2, t3);
	a(4, 0x21); clk_us += 10; t1 = rd(); say(!(t1 & 0xe0), "after 10 us: %02x, not yet", t1);
	a(4, 0x60); a(4, 0x80); a(2, 0xff); a(4, 0x61); clk_us += 500; t1 = rd(); say(!(t1 & 0xe0), "masked: %02x", t1);
	a(4, 0x80); a(3, 0xf0); a(4, 0x42); clk_us += 16 * 320 - 10; t1 = rd(); clk_us += 10; t2 = rd(); say(!(t1 & 0xe0) && (t2 & 0xe0) == 0xa0, "timer 2, 16 steps of 320 us: %02x just before, %02x after", t1, t2);
	a(4, 0x80); a(2, 206); a(4, 0x21); int n = 0; u64 e = clk_us + 1000000; while (clk_us < e) { if (rd() & 0x40) { a(4, 0x80); n++; } clk_us += 3; }
	say(n == 250 || n == 249, "timer 1 as a 250 Hz beat, asked all the time: %d in a second", n);
	a(4, 0x60); a(4, 0x80);
	/* more writes than the queue holds, between two calls of the player */
	clear(); for (int i = 0; i < 3000; i++) w(0x40, i & 63); w(0x40, 63); voice(0, 63, 0, 1, 577, 4); make(1); u32 o = adlib_stat.over;
	say(o > 0 && rms(8000, 4096) > 2800, "queue overrun (%u): the note is there all the same, %.0f rms", o, rms(8000, 4096));
	a(0xb0, 0x20 | 4 << 2 | 2); adlib_reset(); make(.5); say(rms(nb - 1000, 1000) < 1, "machine reset: silent");
}
/* random instruments, against the slow model: at the chip's own rate, sample by sample; then the way the player gets it, by its spectrum */
static int trace_n; static u32 (*trace)[2];
static double bands(const float *x, int len, int n, double fs, double *e)	/* sixth-octave bands from 60 Hz to 9 kHz */
{
	int k = 0; double s = 0; spectrum(x, len, n);
	for (double f = 60; f < 9000; f *= pow(2, 1 / 6.)) { double t = 0; for (int i = f * n / fs; i < f * pow(2, 1 / 6.) * n / fs; i++) t += spec[i]; e[k++] = t; s += t; }
	e[k] = -1; return s;
}
static void t_model(void)
{
	static float ref[1 << 17], own[1 << 17]; srand(7); double worst = 99, mean = 0, bmean = 0, bworst = 0; int cnt = 40;
	for (int t = 0; t < cnt; t++) {
		u8 set[256] = { 0 };
		set[1] = 0x20; for (int s = 0; s < 0x16; s++) { set[0x20 + s] = rand() & 0xf7; set[0x40 + s] = (s % 8 >= 3 ? rand() % 12 : rand() % 48) | (rand() & 0xc0); set[0x60 + s] = (6 + rand() % 10) << 4 | rand() % 9; set[0x80 + s] = rand() % 8 << 4 | rand() % 9; set[0xe0 + s] = t % 2 ? rand() & 3 : 0; }
		for (int c = 0; c < 9; c++) { set[0xa0 + c] = rand(); set[0xb0 + c] = 0x20 | (2 + rand() % 4) << 2 | (1 + rand() % 3); set[0xc0 + c] = rand() & 15; }
		set[0xbd] = rand() & 0xc0;
		int nc = t < 20 ? 1 : 9; if (t >= 30) set[0xbd] |= 0x3f, set[0xb6] &= ~32, set[0xb7] &= ~32, set[0xb8] &= ~32;
		clear(); opl_init(3579545000ull / 72); ref_init();
		for (int r = 0; r < 256; r++) if (r < 0xb0 || r > 0xb8 || r - 0xb0 < nc) { opl_write(r, set[r]); R.r[r] = set[r]; }
		int N = 49716; double s = 0, d = 0;
		for (int i = 0; i < N; i += 64) {
			int32_t b[64] = { 0 }; opl_render(b, 64);
			if (i == N / 64 / 2 * 64) for (int c = 0; c < nc; c++) { int v = set[0xb0 + c] & ~32; opl_write(0xb0 + c, v); R.r[0xb0 + c] = v; }
			for (int j = 0; j < 64 && i + j < N; j++) { ref[i + j] = ref_sample(); own[i + j] = b[j]; s += ref[i + j] * ref[i + j]; d += (own[i + j] - ref[i + j]) * (own[i + j] - ref[i + j]); }
		}
		double snr = 10 * log10((s + 1) / (d + 1)); mean += snr; if (snr < worst) worst = snr;
		/* the player's way */
		double e1[64], e2[64]; bands(ref, 16384, 16384, NAT, e1); double tot = 0; for (int i = 0; e1[i] >= 0; i++) tot += e1[i];
		clear(); for (int r = 0; r < 256; r++) if (r < 0xb0 || r > 0xb8 || r - 0xb0 < nc) w(r, set[r]);
		make(.6); int n2 = 8192, l2 = 16384 * FS / NAT; bands(buf, l2, n2, FS, e2); double er = 0, ws = 0, g = 16384. * 16384 / n2 / l2;
		for (int i = 0; e1[i] >= 0; i++) if (e1[i] > tot * 1e-4) { double q = 10 * log10(e2[i] * g / e1[i]); er += q * q; ws++; }
		er = sqrt(er / ws); bmean += er; if (er > bworst) bworst = er;
		printf("    patch %2d (%s): at the chip's rate %.1f dB below; at the player's, bands differ by %.2f dB rms\n", t, t < 20 ? "one channel" : t < 30 ? "nine channels" : "with rhythm", snr, er);
		if (t < 20) printf("        20 %02x %02x 40 %02x %02x 60 %02x %02x 80 %02x %02x e0 %x %x fn %03x bl %d c0 %x bd %02x\n", set[0x20], set[0x23], set[0x40], set[0x43], set[0x60], set[0x63], set[0x80], set[0x83], set[0xe0], set[0xe3], set[0xa0] | (set[0xb0] & 3) << 8, set[0xb0] >> 2 & 7, set[0xc0], set[0xbd]);
		if (t == 25) wav("t_nine.wav", 22200);
	}
	say(mean / cnt > 20, "slow model, sample by sample at the chip's own rate: difference %.1f dB below the sound in the mean, worst %.1f", mean / cnt, worst);
	say(bmean / cnt < 2.5, "slow model against the player's way, sixth-octave bands to 9 kHz that hold more than 1/10000: %.2f dB rms in the mean, worst patch %.2f", bmean / cnt, bworst);
}
int main(int argc, char **argv)
{
	M.cfg.now_us = now_fn; clk_us = 1000000;
	if (argc == 4 && !strcmp(argv[1], "play")) {
		FILE *f = fopen(argv[2], "rb"); fseek(f, 0, SEEK_END); trace_n = ftell(f) / 8; rewind(f); trace = malloc(trace_n * 8 + 8); fread(trace, 8, trace_n, f); fclose(f);
		clear(); clk_us = trace[0][0]; int i = 0, len = (trace[trace_n - 1][0] - trace[0][0]) / 1e6 * FS; int32_t pk = 0;
		if (len > (1 << 22) - 1024) len = (1 << 22) - 1024;
		while (nb < len) { u64 keep = clk_us, e = keep + 11531; while (i < trace_n && trace[i][0] < e) { clk_us = trace[i][0]; send(trace[i][1] >> 8, trace[i][1]); i++; } clk_us = keep; make(256 / FS); }
		for (int j = 0; j < nb; j++) if (fabsf(buf[j]) > pk) pk = fabsf(buf[j]);
		wav(argv[3], 22200); printf("%d writes, %.1f s, peak %d, at most %u waiting, %u overruns, at most %u channels\n", trace_n, nb / FS, pk, adlib_stat.depth, adlib_stat.over, adlib_stat.most);
		return 0;
	}
	t_freq(); t_level(); t_env(); t_lfo(); t_timers(); t_model();
	printf("%d tests, %d BAD\n", done, bad);
	return bad != 0;
}
