/* vnbgrey.inc: the end of vnbrender.c when built with -DVNB_GREY. See vnbgrey.h and README, "Grey".
 *
 * colour --DAC, tone curve, the panel's levels--> v = 0..192: a third of that is the level, the rest the share of dots that take the next one
 * --> spread over 800 x 600 --> + threshold 0..63, top two bits = the dot. Four lines are made at a time: a byte in each of 800 gate lines. */
#include "vnbgrey.h"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("Os")		/* the firmware has little flash and RAM left: only what runs for each dot is made for speed */
#endif
#define FAST __attribute__((optimize("O2")))
#if defined(__ARM_FEATURE_SIMD32)
#include <arm_acle.h>
#define HALF(a, b) __uhadd8(a, b)
#else
static inline uint32_t HALF(uint32_t a, uint32_t b) { return (a & b) + (((a ^ b) & 0xfefefefe) >> 1); }
#endif
#define HI2 0xc0c0c0c0u

vnbgrey_t vnbgrey = { .modes = 15, .dither = 4, .bend = 12, .level = { 0, 94, 181, 255 }, .gain = 20 };

typedef struct {
	uint32_t line[2][200], acc[200];	/* two of the picture's lines, 800 dots wide; dots of a strip */
	int32_t tag[2];
	uint8_t lut[256];			/* colour -> v */
	uint8_t bright[256];			/* colour -> what the program sends, 0..255 */
	uint16_t hist[32]; uint32_t sampled;
	uint32_t want;
	geom_t g; uint8_t flip, blanks, turns;
} work_t;
typedef char work_fits[sizeof(work_t) <= VNBGREY_WORK ? 1 : -1];
#define GR (*(work_t *)vnbgrey_work)

static int black_or_white(	/* 1, 2; 0: neither */
	const vnbvga_t *v, unsigned c)
{
	unsigned l = lum(v->dac + 3 * dac_index(v, c));
	return l < 2 ? 1 : l > 61 ? 2 : 0;
}
int vnbgrey_wants(const vnbvga_t *v)
{
	geom_t g;
	unsigned m = v->ar[0x12] & 15;

	if (v->flat_on) return 0;
	geometry(v, &g);
	if (g.mode == M_BLANK) return -1;
	if (g.mode == M_TEXT) return 0;
	if (!(vnbgrey.modes & (g.mode == M_256 ? GREY_256 : g.mode == M_CGA ? GREY_CGA : g.dw == 2 ? GREY_16LO : GREY_16HI))) return 0;
	if (g.mode == M_256) return 1;
	if (g.mode == M_CGA) m = 3;
	unsigned white = 0;
	for (unsigned i = 0; i < 16; i++) if (!(i & ~m)) {
		int k = black_or_white(v, i);
		if (!k) return 1;
		white |= k & 2;
	}
	return white ? 0 : -1;			/* all black: a palette on its way */
}

/* 1 if a colour has another grey than before */
static int grey_palette(const vnbvga_t *v, const geom_t *g)
{
	uint32_t gain = g->mode == M_256 || vnbgrey.gain_set ? vnbgrey.gain : 16, bend = vnbgrey.bend, top = 255 * gain / 16, diff = 0;
	const volatile uint8_t *lv = vnbgrey.level;

	for (unsigned i = 0; i < (g->mode == M_256 ? 256u : 16u); i++) {
		const uint8_t *d = v->dac + 3 * (g->mode == M_256 ? i & v->dac_mask : dac_index(v, i));
		uint32_t e = (d[0] * 77 + d[1] * 150 + d[2] * 29) * 260 >> 14, x = e * gain / 16, r, k = 0, n;
		if (e > 255) e = 255;
		/* lighter by the gain, but the lightest quarter is pressed together, not cut off */
		if (top > 255 && x > 192) x = 192 + (x - 192) * 63 / (top - 192);
		if (x > 255) x = 255;
		r = (x * (16 - bend) * 255 + x * x * bend) / (16 * 255);
		while (k < 2 && r >= lv[k + 1]) k++;
		n = lv[k + 1] > lv[k] ? lv[k + 1] - lv[k] : 1;
		r = r > lv[k] ? 64 * k + (64 * (r - lv[k]) + n / 2) / n : 64 * k;
		if (r > 192) r = 192;
		GR.bright[i] = e;
		diff |= GR.lut[i] ^ r;
		GR.lut[i] = r;
	}
	vnbgrey.palettes++;
	return diff != 0;
}

/* A line in 256 colours whose addresses are not those of our memory (chain-4 without doubleword mode, or the other way round: vnbrender.c, line256()): seldom, one byte at a time */
static __attribute__((noinline)) void grey_turned(const vnbvga_t *v, const geom_t *g, uint32_t a, unsigned pan, uint8_t *o, int n)
{
	unsigned k = g->turned == 1 ? 2 : 14;
	for (int i = 0; i < n; i++) { uint32_t x = (a + ((i + pan) >> 2)) & 0xffff; o[i] = ((const uint8_t *)(v->vram + ((x >> k | x << (16 - k)) & 0xffff)))[(i + pan) & 3]; }
}

/* One line of the picture, 800 dots wide. The pixels go to the right end of the line and are spread out from the left, in place. */
static const uint32_t *FAST grey_line(const vnbvga_t *v, const geom_t *g, int row, uint32_t a, unsigned pan, int n)
{
	uint32_t *line = GR.line[row & 1];
	if (GR.tag[row & 1] == row) return line;
	GR.tag[row & 1] = row;
	if (a == NO_LINE) { memset(line, 0, 800); return line; }

	uint8_t *o = (uint8_t *)line, *p = o + 800 - n;
	const uint8_t *lut = GR.lut;
	if (g->mode == M_256) {
		const uint8_t *s = (const uint8_t *)(v->vram + a) + pan;
		uint32_t w;
		if (g->turned) { grey_turned(v, g, a, pan, p, n); s = p; }
		for (int i = 0; i < n; i += 4) {
			memcpy(&w, s + i, 4);
			w = lut[w & 255] | lut[w >> 8 & 255] << 8 | lut[w >> 16 & 255] << 16 | (uint32_t)lut[w >> 24] << 24;
			memcpy(p + i, &w, 4);
		}
		if (!(row & 7) && !g->turned) {		/* a look at the brightness: every fourth pixel of every eighth line */
			for (int i = 0; i < n; i += 4) GR.hist[GR.bright[s[i]] >> 3]++;
			GR.sampled += n / 4;
		}
	} else if (g->mode == M_CGA) {
		const uint8_t *s = (const uint8_t *)(v->vram + a);
		for (int i = 0; i < n; i++) { unsigned x = i + pan; p[i] = lut[s[4 * (x >> 3) + (x >> 2 & 1)] >> (6 - 2 * (x & 3)) & 3]; }
	} else {
		const uint32_t *s = v->vram + a;
		uint32_t last = ~*s & g->planes, c[2];
		for (int i = -(int)pan; i < n; i += 8) {	/* eight pixels to a word; the first ones may lie left of the line */
			uint32_t w = *s++ & g->planes;
			if (w != last) {
				last = w;
				c[0] = c[1] = 0;
				for (int k = 0; k < 8; k++, w <<= 1) c[k >> 2] |= (uint32_t)lut[(w >> 7 & 0x01010101) * 0x01020408 >> 24] << (8 * (k & 3));
			}
			if (i >= 0 && i + 8 <= n) memcpy(p + i, c, 8);
			else for (int k = 0; k < 8; k++) if (i + k >= 0 && i + k < n) p[i + k] = ((uint8_t *)c)[k];
		}
	}
	if (n == 320) {				/* two pixels to five dots, the middle one half of each */
		for (int i = 0; i < 80; i++, p += 4, o += 10) {
			uint32_t w = *(uint32_t *)p, h = HALF(w, w >> 8), x = w >> 8 & 255;
			uint32_t y = (w & 255) * 0x101 | (h & 255) << 16 | x << 24;
			memcpy(o, &y, 4); o[4] = x;
			x = w >> 24;
			y = (w >> 16 & 255) * 0x101 | (h & 0xff0000) | x << 24;
			memcpy(o + 5, &y, 4); o[9] = x;
		}
	} else if (n == 640) {			/* four pixels to five dots: a, b with a quarter of a, half of b and c, c with a quarter of d, d */
		for (int i = 0; i < 160; i++, p += 4, o += 5) {
			uint32_t w = *(uint32_t *)p, w1 = w >> 8, h = HALF(w, w1);
			uint32_t y = (w & 255) | (HALF(h, w1) & 255) << 8 | (h & 0xff00) << 8 | (HALF(h, w) & 0xff0000) << 8;
			memcpy(o, &y, 4); o[4] = w >> 24;
		}
	} else if (n != 800) {
		uint32_t at = 0;
		for (int i = 0; i < 800; i++) {	/* a dot covers n/800 of a pixel, or some of two */
			unsigned c = *p;
			at += n;
			if (at >= 800) { at -= 800; if (at && p + 1 < (uint8_t *)line + 800) c += ((int)p[1] - (int)c) * (int)(at * 256 / n) >> 8; p++; }
			o[i] = c;
		}
	}
	return line;
}

/* 100 times four columns of four lines: s[0] is what comes first in the gate lines; from the words at `from' on */
static void VNBVGA_HOT FAST grey_strip(uint8_t *d, const uint32_t *const *s, const uint32_t *t, int from)
{
	const uint32_t *s0 = s[0] + from, *s1 = s[1] + from, *s2 = s[2] + from, *s3 = s[3] + from, *e = s0 + 100;
	uint32_t t0 = t[0], t1 = t[1], t2 = t[2], t3 = t[3];
	while (s0 < e) {
		uint32_t x = ((*s0++ + t0) & HI2) | ((*s1++ + t1) & HI2) >> 2 | ((*s2++ + t2) & HI2) >> 4 | ((*s3++ + t3) & HI2) >> 6;
		d[0] = x; d[150] = x >> 8; d[300] = x >> 16; d[450] = x >> 24;
		d += 600;
	}
}
static void VNBVGA_HOT FAST grey_bytes(uint8_t *d, int step, const uint8_t *s) { for (const uint8_t *e = s + 400; s < e; d += step) *d = *s++; }

/* a line of dots into the strip; q: quarters of line b in it */
static void VNBVGA_HOT FAST grey_add(uint32_t *acc, const uint32_t *a, const uint32_t *b, int q, uint32_t t)
{
#define EACH(e) for (int i = 0; i < 200; i++) { uint32_t w = (e); acc[i] = (acc[i] >> 2 & 0x3f3f3f3f) | ((w + t) & HI2); }
	switch (q) {
	case 0: EACH(a[i]) break;
	case 1: EACH(HALF(a[i], HALF(a[i], b[i]))) break;
	case 2: EACH(HALF(a[i], b[i])) break;
	default: EACH(HALF(b[i], HALF(a[i], b[i])))
	}
}

/* The gain that brings the picture's bright end to white, followed slowly and in steps, so that a flash or a dark corner does not make
 * the whole picture jump. Returns 1 if it is another one now. */
static int grey_gain(void)
{
	uint32_t want = vnbgrey.gain_set, n = 0, b = 32, gain = vnbgrey.gain;

	if (want) { GR.sampled = 0; GR.want = vnbgrey.gain = want; return want != gain; }
	if (GR.sampled >= 1000) {		/* half of the picture and more was looked at */
		while (b && n * 50 <= GR.sampled) n += GR.hist[--b];
		b = b * 8 + 7;
		vnbgrey.bright = b;
		memset(GR.hist, 0, sizeof GR.hist); GR.sampled = 0;
		if (b >= 48) {			/* else fading, or nothing there: as it is */
			GR.want = 255 * 16 / b;
			if (GR.want > 27) GR.want = 27;
		}
	}
	if (GR.want + 1 >= gain && GR.want <= gain + 1) { GR.turns = 0; return 0; }
	if (++GR.turns < 4) return 0;
	GR.turns = 0;
	vnbgrey.gain = GR.want > gain ? gain + 1 : gain - 1;
	return 1;
}

int VNBVGA_HOT vnbgrey_render(vnbvga_t *v, uint8_t *a, uint8_t *b, int flip, int all)
{
	static const uint8_t bayer2[4] = { 0, 2, 3, 1 };
	struct { uint32_t a; int row; uint8_t ch, pan; } ln[8];
	uint32_t t[4];
	geom_t g;
	scan_t s;
	int n, rows, next = 0, drew = 0;

	if (v->ar_index & 0x20 || all) GR.blanks = 0;
	else if (GR.blanks < 3) { GR.blanks++; return 0; }
	for (int i = 0; i < VNBVGA_BLOCKS / 32; i++) {	/* as in vnbvga_render_1bpp */
		uint32_t m = 0;
		volatile uint32_t *f = (volatile uint32_t *)(v->dirty + 32 * i);
		for (int j = 0; j < 8; j++)
			if (f[j])
				for (int k = 0; k < 4; k++)
					if (v->dirty[32 * i + 4 * j + k]) { v->dirty[32 * i + 4 * j + k] = 0; m |= 1u << (4 * j + k); }
		v->seen[i] = m;
	}
	__sync_synchronize();
	geometry(v, &g);
	if (memcmp(&g, &GR.g, sizeof g) || GR.flip != flip || g.turned) all = 1;
	GR.g = g; GR.flip = flip;
	vnbgrey.mode = g.mode;
	if (g.mode == M_BLANK || g.mode == M_TEXT) {
		if (all) { memset(a, 0, 60000); memset(b, 0, 60000); }
		return all;
	}
	if (!GR.want) GR.want = vnbgrey.gain;
	if (all) { GR.sampled = 0; memset(GR.hist, 0, sizeof GR.hist); }
	if (grey_gain() | v->pal_touched | vnbgrey.touched | all) {
		if (vnbgrey.touched) all = 1;
		v->pal_touched = 0; vnbgrey.touched = 0;
		all |= grey_palette(v, &g);
	}
	n = g.w / g.dw; if (n > 800) n = 800;
	n &= ~3;
	rows = g.h / g.repeat;
	if (rows > 600) rows = 600;
	vnbgrey.w = n; vnbgrey.h = rows;
	for (int y = 0; y < 4; y++) {
		t[y] = 0;
		for (int x = 0; x < 4; x++) {
			unsigned c = vnbgrey.dither == 2 ? bayer2[(y & 1) * 2 + (x & 1)] * 16 + 8 : bayer4[y][x] * 4 + 2;
			t[y] |= c << (8 * x);
		}
	}
	GR.tag[0] = GR.tag[1] = -1;
	scan_start(&g, &s);
	uint32_t words = scan_words(&g, g.pan, n * g.dw);

	for (int k = 0; k < 150; k++) {
		int at[4], q[4], mixed = 0, ch = all;
		for (int i = 0; i < 4; i++) {	/* a line of dots covers rows/600 of a line of the picture, or some of two */
			int pos = (4 * k + i) * rows, r = pos / 600, room = 600 - pos % 600;
			q[i] = rows <= room ? 0 : ((rows - room) * 4 + rows / 2) / rows;
			if (q[i] == 4) { q[i] = 0; r++; }
			if (r + 1 >= rows) { if (r >= rows) r = rows - 1; q[i] = 0; }
			at[i] = r;
			mixed |= q[i];
			for (int e = r + (q[i] != 0); next <= e; next++) {
				uint32_t x = scan_addr(&g, &s, words);
				ln[next & 7].a = x; ln[next & 7].pan = s.pan; ln[next & 7].ch = x != NO_LINE && seen(v, x, x + words - 1);
				for (int j = 0; j < g.repeat; j++) scan_next(&g, &s);
			}
			ch |= ln[r & 7].ch | (q[i] ? ln[(r + 1) & 7].ch : 0);
		}
		if (!ch) continue;
#define LINE(r) grey_line(v, &g, r, ln[(r) & 7].a, ln[(r) & 7].pan, n)
		if (!flip && !mixed && at[3] - at[0] < 2) {
			const uint32_t *p[4]; uint32_t tt[4];
			for (int i = 0; i < 4; i++) { p[i] = LINE(at[3 - i]); tt[i] = t[3 - i]; }
			grey_strip(a + 149 - k, p, tt, 0);
			grey_strip(b + 149 - k, p, tt, 100);
		} else {
			for (int i = 0; i < 4; i++) {
				int j = flip ? 3 - i : i;
				const uint32_t *la = LINE(at[j]), *lb = q[j] ? LINE(at[j] + 1) : la;
				grey_add(GR.acc, la, lb, q[j], t[j]);
			}
			const uint8_t *o = (const uint8_t *)GR.acc;
			if (!flip) { grey_bytes(a + 149 - k, 150, o); grey_bytes(b + 149 - k, 150, o + 400); }
			else { grey_bytes(b + 399 * 150 + k, -150, o); grey_bytes(a + 399 * 150 + k, -150, o + 400); }
		}
		vnbgrey.bands++;
		drew = 1;
	}
	v->changed_y0 = 0; v->changed_y1 = 599;
	if (drew) vnbgrey.pictures++;
	return drew;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
