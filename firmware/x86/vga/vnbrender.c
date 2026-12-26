/* vnbrender.c: the picture, as black and white dots for the panel, and in colour for tests. See README.md. */
#include <string.h>
#include "vnbvga.h"

#ifndef VNBVGA_HOT
#define VNBVGA_HOT
#endif
#define MAXCOLS 132
#define MAXW 1024

enum { M_BLANK, M_TEXT, M_PLANAR, M_CGA, M_256 };

/* What the registers say the picture is. Compared as a block: a change draws everything again. */
typedef struct {
	uint8_t mode, dw;		/* dw: dots of the screen to a pixel or character dot */
	uint8_t pan, unpan;		/* AR13; unpan: the part below the split is not panned */
	uint16_t w, h;			/* dots, scan lines */
	uint16_t repeat;		/* scan lines to a row */
	uint16_t cga;			/* CR17 bits 0, 1, 6 */
	uint32_t start, pitch;		/* VGA addresses */
	int32_t split;			/* the last scan line above the split */
	uint32_t planes;		/* AR12 spread over a word */
	/* text */
	uint16_t cols, ch, preset, under;
	uint32_t font[2];		/* byte offsets into vram */
	uint8_t nine, dup9, blink;
	uint8_t enlarge, two, rule;
	uint8_t turned;			/* 256 colours: the CRT controller's addresses are not those of our memory: 1 or 2, see line256() */
	uint16_t opt;
} geom_t;
typedef char geom_fits[sizeof(geom_t) <= sizeof(((vnbvga_t *)0)->sig) ? 1 : -1];

static const uint32_t spread4[16] = {
	0x00000000, 0x000000ff, 0x0000ff00, 0x0000ffff, 0x00ff0000, 0x00ff00ff, 0x00ffff00, 0x00ffffff,
	0xff000000, 0xff0000ff, 0xff00ff00, 0xff00ffff, 0xffff0000, 0xffff00ff, 0xffffff00, 0xffffffff
};

static void geometry(const vnbvga_t *v, geom_t *g)
{
	const uint8_t *cr = v->cr, *sr = v->sr, *ar = v->ar;
	int vbe = v->vbe[4] & 1, lc;

	memset(g, 0, sizeof *g);
	g->opt = v->opt;
	if (!(v->ar_index & 0x20))
		return;				/* the palette is being written: the screen is off */
	g->h = (cr[0x12] | (cr[7] & 2) << 7 | (cr[7] & 0x40) << 3) + 1;
	g->cols = cr[1] + 1;
	g->dw = sr[1] & 8 ? 2 : 1;
	g->start = vbe ? v->vbe_start : (uint32_t)(cr[0x0c] << 8 | cr[0x0d]);
	g->pitch = vbe ? v->vbe[6] / 8u : cr[0x13] * 2u;	/* the BIOS writes CR13 after the dispi registers */
	if (!(v->gr[6] & 1)) {
		unsigned m = sr[3];
		g->mode = M_TEXT;
		g->ch = (cr[9] & 31) + 1;
		g->nine = !(sr[1] & 1);
		g->w = g->cols * (8 + g->nine) * g->dw;
		g->preset = (cr[8] & 31) < g->ch ? cr[8] & 31 : 0;
		g->under = cr[0x14] & 31;
		g->font[0] = ((m >> 4 & 1) | (m << 1 & 6)) << 15 | 2;
		g->font[1] = ((m >> 5 & 1) | (m >> 1 & 6)) << 15 | 2;
		g->dup9 = ar[0x10] >> 2 & 1;
		g->blink = ar[0x10] >> 3 & 1;
		return;
	}
	g->repeat = cr[9] & 0x80 ? 2 : (cr[9] & 31) + 1;
	g->cga = cr[0x17] & 0x43;
	g->planes = spread4[ar[0x12] & 15];
	if (v->gr[5] & 0x40) {
		g->mode = M_256;
		g->dw = 2;
		g->w = g->cols * 8;
		g->pan = ar[0x13] >> 1 & 3;
		if (VNBVGA_TURN && (sr[4] >> 3 ^ cr[0x14] >> 6) & 1) g->turned = sr[4] & 8 ? 1 : 2;
	} else {
		g->mode = v->gr[5] & 0x20 ? M_CGA : M_PLANAR;
		g->w = g->cols * 8 * g->dw;
		g->pan = ar[0x13] & 7;
	}
	if (vbe) g->pan = 0;
	g->unpan = ar[0x10] >> 5 & 1;
	/* Line compare. Where rows are drawn more than once the split falls on the start of a row. */
	lc = cr[0x18] | (cr[7] & 0x10) << 4 | (cr[9] & 0x40) << 3;
	g->split = vbe ? 0xffff : (lc + 1) / g->repeat * g->repeat - 1;
}

/* ---- the scan lines of a graphics picture, one after another */

typedef struct { uint32_t base; uint16_t row, rep, y; uint8_t pan; } scan_t;
#define NO_LINE 0xffffffffu

static void scan_start(const geom_t *g, scan_t *s)
{
	s->base = g->start; s->row = s->rep = s->y = 0; s->pan = g->pan;
	if (g->split < 0) { s->base = 0; if (g->unpan) s->pan = 0; }
}
/* the VGA address of this line, or NO_LINE if it runs past the video memory; words: how many it reads */
static uint32_t scan_addr(const geom_t *g, const scan_t *s, uint32_t words)
{
	uint32_t a = s->base;
	if (!(g->cga & 1)) {
		unsigned sh = g->cga & 0x40 ? 13 : 12;
		a = (a & ~(1u << sh)) | (s->row & 1u) << sh;
	}
	if (!(g->cga & 2))
		a = (a & ~0x2000u) | (s->row & 2u) << 12;
	a &= 0xffff;
	return words > 0x10000 - a ? NO_LINE : a;
}
static void scan_next(const geom_t *g, scan_t *s)
{
	if (++s->rep >= g->repeat) {
		unsigned mask = ~g->cga & 3;
		if ((s->row & mask) == mask) s->base += g->pitch;
		s->row++; s->rep = 0;
	}
	if (s->y++ == g->split) {
		s->base = 0; s->row = s->rep = 0;
		if (g->unpan) s->pan = 0;
	}
}
static uint32_t scan_words(const geom_t *g, unsigned pan, unsigned w)
{
	unsigned px = (w - 1) / g->dw + pan;
	return g->mode == M_256 ? px / 4 + 1 : px / 8 + 1;
}

/* The bytes of a line in 256 colours, from the CRT controller's address a on. Doubleword mode (CR14) and chain-4 go together (mode 13h), or both are off (games
 * that turn pages): then our memory lies in the CRT controller's order. One without the other: fetched word by word (vnbvga.c, turn()). */
static const uint8_t *line256(const vnbvga_t *v, const geom_t *g, uint32_t a, uint32_t words, uint32_t *buf)
{
	unsigned k = g->turned == 1 ? 2 : 14;
	if (!g->turned) return (const uint8_t *)(v->vram + a);
	if (words > MAXW / 8 + 1) words = MAXW / 8 + 1;
	for (uint32_t i = 0; i < words; i++, a++) buf[i] = v->vram[(a >> k | a << (16 - k)) & 0xffff];
	return (const uint8_t *)buf;
}

/* ---- colours */

static unsigned dac_index(const vnbvga_t *v, unsigned c)
{
	unsigned i = v->ar[c];
	i = v->ar[0x10] & 0x80 ? (v->ar[0x14] & 15) << 4 | (i & 15) : (v->ar[0x14] & 12) << 4 | (i & 63);
	return i & v->dac_mask;
}
static uint32_t rgb_of(const uint8_t *d)
{
	uint32_t c = 0;
	for (int i = 0; i < 3; i++) c = c << 8 | d[i] << 2 | (d[i] & 1) * 3;
	return c;
}
/* brightness, 0..63, of what the DAC sends out: the code value, not the light it makes, which is what a dithered
 * screen has to match for Windows' greys to look like themselves (README) */
static unsigned lum(const uint8_t *d) { return (d[0] * 77 + d[1] * 150 + d[2] * 29) >> 8; }

/* The dots of the frame are the bytes of plane 0 from 0 on, 100 a line, 1 = white, whatever is in the other planes */
int vnbvga_flat_picture(const vnbvga_t *v)
{
	geom_t g;
	unsigned m = v->ar[0x12] & 15;

	geometry(v, &g);
	if (g.mode != M_PLANAR || g.w != 800 || g.h != 600 || g.dw != 1 || g.repeat != 1 || (g.cga & 3) != 3 || g.start || g.pitch != 100 || g.pan
	    || g.split < 599 || !(m & 1))
		return 0;
	for (unsigned i = 0; i < 16; i++) if (!(i & ~m)) {
		const uint8_t *d = v->dac + 3 * dac_index(v, i);
		uint8_t want = i & 1 ? 63 : 0;
		if (d[0] != want || d[1] != want || d[2] != want) return 0;
	}
	return 1;
}

int vnbvga_render_rgb(vnbvga_t *v, uint32_t *dst, int dst_w, int dst_h, int stride)
{
	geom_t g;
	uint32_t pal[256];
	const uint8_t *vb = (const uint8_t *)v->vram;
	uint32_t buf[MAXW / 8 + 1];
	int x0, y0;

	vnbvga_flat_sync(v);
	geometry(v, &g);
	for (int y = 0; y < dst_h; y++) memset((uint8_t *)dst + y * stride, 0, 4 * dst_w);
	if (g.mode == M_BLANK) return 1;
	if (g.mode == M_TEXT && (g.w > dst_w || g.h > dst_h)) return 0;
	if (g.w > dst_w) g.w = dst_w;
	if (g.h > dst_h) g.h = dst_h;
	x0 = (dst_w - g.w) / 2; y0 = (dst_h - g.h) / 2;
	for (int i = 0; i < 256; i++)
		pal[i] = rgb_of(v->dac + 3 * (g.mode == M_256 ? (unsigned)(i & v->dac_mask) : dac_index(v, i & 15)));

	if (g.mode == M_TEXT) {
		uint32_t now = v->now_us ? v->now_us(v->now_arg) : 0, cpos = v->cr[0x0e] << 8 | v->cr[0x0f];
		int con = v->hold_cursor >= 0 ? v->hold_cursor : now / 133333 & 1, bon = v->hold_blink >= 0 ? v->hold_blink : now / 266666 & 1;
		for (int y = 0; y < g.h; y++) {
			uint32_t *d = (uint32_t *)((uint8_t *)dst + (y + y0) * stride) + x0;
			unsigned row = (y + g.preset) / g.ch, l = (y + g.preset) % g.ch;
			for (unsigned c = 0; c < g.cols; c++) {
				uint32_t a = g.start + row * g.pitch + c;
				unsigned chr = vb[4 * (a & 0x7fff)], at = vb[4 * (a & 0x7fff) + 1];
				unsigned bits = vb[g.font[at >> 3 & 1] + 128 * chr + 4 * l];
				uint32_t text = pal[at & 15], fg = text, bg = pal[g.blink ? at >> 4 & 7 : at >> 4];
				bits = bits << 1 | ((chr & 0xe0) == 0xc0 && g.dup9 ? bits & 1 : 0);
				if ((at & 0x77) == 1 && l == g.under) bits = 0x1ff;
				if (g.blink && at & 0x80 && !bon) fg = bg;
				if (a == cpos && con && !(v->cr[0x0a] & 0x20) && l >= (v->cr[0x0a] & 31u) && l <= (v->cr[0x0b] & 31u)) { bits = 0x1ff; fg = text; }
				for (int i = 0; i < 8 + g.nine; i++)
					for (int k = 0; k < g.dw; k++) *d++ = bits >> (8 - i) & 1 ? fg : bg;
			}
		}
		return 1;
	}
	scan_t s;
	scan_start(&g, &s);
	for (int y = 0; y < g.h; y++, scan_next(&g, &s)) {
		uint32_t *d = (uint32_t *)((uint8_t *)dst + (y + y0) * stride) + x0;
		uint32_t a = scan_addr(&g, &s, scan_words(&g, s.pan, g.w));
		if (a == NO_LINE) continue;
		const uint8_t *b256 = g.mode == M_256 ? line256(v, &g, a, scan_words(&g, s.pan, g.w), buf) : 0;
		for (int x = 0; x < g.w; x++) {
			unsigned px = x / g.dw + s.pan, k;
			if (g.mode == M_256) k = b256[px];
			else if (g.mode == M_CGA) k = vb[4 * (a + px / 8) + (px >> 2 & 1)] >> (6 - 2 * (px & 3)) & 3;
			else {
				uint32_t t = (v->vram[a + px / 8] & g.planes) >> (7 - (px & 7)) & 0x01010101;
				k = t * 0x01020408 >> 24;
			}
			*d++ = pal[k];
		}
	}
	return 1;
}

/* ---- dots */

/* White dots of the nine brightness steps, 8 x 8, for the 16-colour modes and text backgrounds. Chosen one by one rather
 * than cut from one threshold matrix (README): 1/8 is the knight's-move lattice x + 3y = 0 (mod 8); 1/4 is x + 2y = 0
 * (mod 4), which has as many dots on the black as on the white squares of a chessboard, so that a chessboard of two
 * colours, Windows' own grey, comes out the same wherever it starts; 3/8 fills the 1/8 lattice up; 1/2 is the chessboard. */
static int white_dot(unsigned tone, unsigned x, unsigned y)
{
	unsigned a = (x + 3 * y) & 7;
	switch (tone) {
	case 0: return 0;
	case 1: return a == 0;
	case 2: return ((x + 2 * y) & 3) == 0;
	case 3: return a == 0 || a == 3 || a == 6;
	case 4: return (x ^ y) & 1;
	case 9: return (y & 3) == 0 && x == (y & 4 ? 4u : 0u);	/* 1/32: dark blue, a title bar with letters in it */
	default: return !white_dot(8 - tone, x, y);
	}
}
static uint8_t dot_byte(unsigned tone, unsigned y)
{
	unsigned b = 0;
	for (unsigned x = 0; x < 8; x++) b = b << 1 | white_dot(tone, x, y);
	return b;
}
static const uint8_t bayer4[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

/* 16 bytes, one for each colour, as a function of four planes' bits: eight dots in some 20 operations */
static void mux_make(vnb_mux_t *m, const uint8_t *b)
{
	m->e0 = b[0] | b[2] << 8 | b[4] << 16 | (uint32_t)b[6] << 24;
	m->x0 = m->e0 ^ (b[1] | b[3] << 8 | b[5] << 16 | (uint32_t)b[7] << 24);
	m->e1 = b[8] | b[10] << 8 | b[12] << 16 | (uint32_t)b[14] << 24;
	m->x1 = m->e1 ^ (b[9] | b[11] << 8 | b[13] << 16 | (uint32_t)b[15] << 24);
}
static inline uint32_t mux(const vnb_mux_t *m, uint32_t pl)
{
	uint32_t p0 = (pl & 255) * 0x01010101u, p1 = (pl >> 8 & 255) * 0x00010001u, p2 = pl >> 16 & 255, p3 = (pl >> 24) * 0x01010101u;
	uint32_t a = m->e0 ^ (m->x0 & p0), b = m->e1 ^ (m->x1 & p0);
	a ^= (a ^ b) & p3;
	a ^= (a ^ a >> 8) & p1;
	return (a ^ ((a ^ a >> 16) & p2)) & 255;
}

/* The palette in dots. Returns 1 if anything in it is different from before. */
static int new_palette(vnbvga_t *v)
{
	uint8_t t[16], l16[16], b[16];
	int blacks = 0, whites = 0;
	uint32_t sum = 0;

	for (int i = 0; i < 16; i++) {
		const uint8_t *d = v->dac + 3 * dac_index(v, i);
		unsigned l = l16[i] = lum(d);
		sum = (sum ^ (d[0] | d[1] << 8 | d[2] << 16)) * 16777619u + i;
		/* only black is black and only white is white; between them, steps of an eighth */
		if (v->rule) {			/* on the colours as 8-bit values, with the usual weights */
			uint32_t c = rgb_of(d), r = c >> 16, g = c >> 8 & 255, b8 = c & 255;
			uint32_t y = (r * 19595 + g * 38470 + b8 * 7471 + 0x8000) >> 16;
			uint32_t hi = r > g ? r : g, lo = r < g ? r : g;
			if (b8 > hi) hi = b8;
			if (b8 < lo) lo = b8;
			t[i] = hi - lo < 24 && y > 96 && y < 160 ? 4 : y >= 160 ? 8 : 0;
		} else t[i] = l < 2 ? 0 : l > 61 ? 8 : l < 8 ? 9 : l < 12 ? 1 : l > 51 ? 7 : (l * 8 + 31) / 63;
		blacks += t[i] == 0; whites += t[i] == 8;
	}
	if (sum == v->pal_sum && !v->force)
		return 0;
	v->pal_sum = sum;
	v->two_planes = 0xff;			/* find_two() has to look again */
	memcpy(v->tone, t, 16);
	memcpy(v->lum16, l16, 16);
	v->plain_bw = blacks == 1 && whites == 1 && t[0] == 0 && t[15] == 8;
	for (int y = 0; y < 8; y++) {
		for (int i = 0; i < 16; i++)
			if (v->opt & VNB_BAYER) {
				b[i] = 0;
				for (int x = 0; x < 8; x++) b[i] = b[i] << 1 | (l16[i] * 16 > bayer4[y & 3][x & 3] * 63 + 31);
			} else b[i] = dot_byte(t[i], y);
		mux_make(&v->mdots[y], b);
	}
#define TABLE(m, cond) do { for (int i = 0; i < 16; i++) b[i] = (cond) ? 255 : 0; mux_make(&v->m, b); } while (0)
	TABLE(mlight, t[i] > 4 && t[i] < 8);
	TABLE(mdark, (t[i] > 0 && t[i] < 4) || t[i] == 9);
	TABLE(mblack, t[i] == 0);
	TABLE(mwhite, t[i] == 8);
	return 1;
}

/* Is this a picture in black and white only (mode 11h; a two-colour driver)? Then its dots are the planes' own bits. */
static void find_two(vnbvga_t *v)
{
	unsigned m = v->ar[0x12] & 15, used = 0, ones = 0;

	v->two_planes = m;
	v->two = 0;
	for (int i = 0; i < 16; i++) if (!(i & ~m)) {
		if (v->tone[i] != 0 && v->tone[i] != 8) return;
		used |= 1u << i;
		if (v->tone[i]) ones |= 1u << i;
	}
	v->two = 15;
	static const uint16_t is[5] = { 0xaaaa, 0xcccc, 0xf0f0, 0xff00, 0xfffe };
	for (int k = 0; k < 5; k++) {
		if (ones == (is[k] & used)) { v->two = k + 1; return; }
		if (ones == (~is[k] & used)) { v->two = k + 9; return; }
	}
}
static void VNBVGA_HOT two_line(const vnbvga_t *v, uint8_t *line, const uint32_t *p, int n, uint32_t planes)
{
	int k = (v->two & 7) - 1;
	uint8_t inv = v->two & 8 ? 255 : 0;
	if (v->two == 15) while (n--) *line++ = mux(&v->mwhite, *p++ & planes);
	else if (k < 4) for (const uint8_t *b = (const uint8_t *)p + k; n--; b += 4) *line++ = *b ^ inv;
	else while (n--) { uint32_t o = *p++ & planes; o |= o >> 16; *line++ = (o | o >> 8) ^ inv; }
}

static inline uint8_t mirror(uint32_t b)
{
	b = (b & 0xf0) >> 4 | (b & 0x0f) << 4;
	b = (b & 0xcc) >> 2 | (b & 0x33) << 2;
	return (b & 0xaa) >> 1 | (b & 0x55) << 1;
}
/* n bytes of dots (1 = white, bit 7 left) to the panel */
static void put(const vnbvga_t *v, uint8_t *d, const uint8_t *s, int n)
{
	uint8_t inv = v->opt & VNB_BLACK_IS_1 ? 255 : 0;
	if (v->opt & VNB_LSB_LEFT) while (n--) *d++ = mirror(*s++) ^ inv;
	else while (n--) *d++ = *s++ ^ inv;
}

static inline int seen(const vnbvga_t *v, uint32_t first, uint32_t last)
{
	for (first >>= 6, last >>= 6; first <= last; first++)
		if (v->seen[(first & 1023) >> 5] >> (first & 31) & 1) return 1;
	return 0;
}
static void wrote(vnbvga_t *v, int y0, int y1)
{
	if (v->changed_y0 < 0 || y0 < v->changed_y0) v->changed_y0 = y0;
	if (y1 > v->changed_y1) v->changed_y1 = y1;
}

/* ---- text */

/* How often each scan line of a cell is drawn, to make 3 lines of 2. The strokes of the VGA's letters that lie flat are in
 * lines 2, 5, 7, 11 and 14 (8 x 16 font) and 0, 3 and 6 (8 x 8): those stay one line high, all of them, and what is
 * between them is stretched. */
static const uint8_t stretch16[16] = { 1, 2, 1, 2, 2, 1, 2, 1, 2, 2, 2, 1, 1, 2, 1, 1 };
static const uint8_t stretch8[8] = { 1, 2, 2, 1, 2, 2, 1, 1 };

typedef struct { uint32_t glyph; uint8_t kind, at; } cell_t;	/* glyph: offset into vram of line 0 */
enum { C_LETTER, C_LEFT, C_DUP, C_SHADE, C_EMPTY };

typedef struct { uint8_t *p; uint32_t w; unsigned room; } pack_t;
static inline void pack(pack_t *k, uint32_t bits, unsigned n)
{
	if (n < k->room) { k->room -= n; k->w |= bits << k->room; return; }
	n -= k->room;
	k->w |= bits >> n;
	k->p[0] = k->w >> 24; k->p[1] = k->w >> 16; k->p[2] = k->w >> 8; k->p[3] = k->w;
	k->p += 4;
	k->room = 32 - n;
	k->w = n ? bits << k->room : 0;
}
static inline void pack_end(pack_t *k)
{
	for (unsigned r = k->room; r < 32; r += 8, k->w <<= 8) *k->p++ = k->w >> 24;
}
static uint32_t twice(uint32_t b)	/* every bit two times */
{
	b = (b | b << 8) & 0x00ff00ff; b = (b | b << 4) & 0x0f0f0f0f;
	b = (b | b << 2) & 0x33333333; b = (b | b << 1) & 0x55555555;
	return b | b << 1;
}

typedef struct {
	cell_t c[MAXCOLS];
	uint8_t g[3][MAXW / 8 + 4];	/* the letters' dots of three scan lines */
	int8_t tag[3];
	uint8_t base[MAXW / 8 + 4];	/* 1: white paper, black letters */
	uint8_t m1[MAXW / 8 + 4], m2[MAXW / 8 + 4];	/* papers with one dot in 32 (blue, cyan), in 8 (other colours) */
} textrow_t;

static uint8_t *glyph_line(const vnbvga_t *v, const geom_t *g, textrow_t *t, int l, int cw, int cur0, int cur1, int curcol)
{
	const uint8_t *vb = (const uint8_t *)v->vram + 4 * l;
	unsigned full = (1u << cw) - 1, ext = cw - 8;
	int i = l % 3;
	uint8_t *out = t->g[i];

	if (t->tag[i] == l) return out;
	t->tag[i] = l;
	pack_t k = { out, 0, 32 };
	for (int c = 0; c < g->cols; c++) {
		const cell_t *e = &t->c[c];
		uint32_t b = vb[e->glyph];
		switch (e->kind) {
		case C_LETTER: b = ext ? b << 1 : b; break;	/* 10 dots: one free on each side */
		case C_LEFT: b <<= ext; break;
		case C_DUP: b = b << ext | (b & 1 ? (1u << ext) - 1 : 0); break;
		case C_SHADE: b = b << ext | b >> (8 - ext); break;
		default: b = 0; break;
		}
		if (l == g->under && (e->at & 0x77) == 1 && e->kind != C_EMPTY) b = full;
		if (c == curcol && l >= cur0 && l <= cur1) b = full;
		if (g->dw == 2) pack(&k, twice(b), 2 * cw); else pack(&k, b, cw);
	}
	pack_end(&k);
	return out;
}

static __attribute__((noinline)) int VNBVGA_HOT text_1bpp(vnbvga_t *v, const geom_t *g, uint8_t *dst, int dst_w, int dst_h, int stride, int all)
{
	textrow_t t;
	const uint8_t *vb = (const uint8_t *)v->vram;
	uint32_t now = v->now_us ? v->now_us(v->now_arg) : 0;
	int con = v->hold_cursor >= 0 ? v->hold_cursor : now / 133333 & 1, bon = v->hold_blink >= 0 ? v->hold_blink : now / 266666 & 1;
	int cols = g->cols > MAXCOLS ? MAXCOLS : g->cols, wide = !(v->opt & VNB_TEXT_1TO1);
	int cw = wide ? dst_w / (cols * g->dw) : 8 + g->nine, tall, x0, y0, outh, n, rows, drew = 0;
	geom_t gg = *g;

	if (cw > 10) cw = 10;
	if (cw < 8) cw = 8;
	if (cols > dst_w / (cw * g->dw)) cols = dst_w / (cw * g->dw);	/* what does not fit is cut off */
	gg.cols = cols;
	g = &gg;
	tall = wide && g->h * 3 / 2 <= dst_h;
	outh = tall ? g->h * 3 / 2 : g->h;
	if (outh > dst_h) outh = dst_h;
	n = (cols * cw * g->dw + 7) / 8;
	x0 = (dst_w - cols * cw * g->dw) / 16;
	y0 = (dst_h - outh) / 2;
	rows = (g->h + g->preset + g->ch - 1) / g->ch;
	if (rows > 64) rows = 64;

	/* the cursor */
	uint32_t pos = (uint32_t)(v->cr[0x0e] << 8 | v->cr[0x0f]) - g->start, cur;
	int crow = g->pitch ? pos / g->pitch : 0, ccol = g->pitch ? pos % g->pitch : pos, cur0 = v->cr[0x0a] & 31, cur1 = v->cr[0x0b] & 31;
	if (v->cr[0x0a] & 0x20 || !con || pos > 0x7fff || ccol >= cols || crow >= rows || cur0 > cur1) crow = -1;
	cur = crow < 0 ? 0xffffffff : pos | cur0 << 16 | cur1 << 21 | 1u << 26;
	int crow_old = cur != v->last_cursor ? v->last_cursor_row : -1, crow_new = cur != v->last_cursor ? crow : -1;
	v->last_cursor = cur;
	v->last_cursor_row = crow;
	int blinked = bon != v->last_blink;
	v->last_blink = bon;

	int y = 0;		/* panel lines from y0 */
	for (int r = 0; r < rows; r++) {
		int first = r ? 0 : g->preset, last = g->ch, top = r * g->ch - g->preset, lines = 0;
		uint8_t rep[32], src[66];
		if (g->h - top < last) last = g->h - top;
		for (int l = first; l < last; l++) {
			rep[l] = !tall ? 1 : g->ch == 16 ? stretch16[l] : g->ch == 8 ? stretch8[l] : 1 + ((top + l) & 1);
			for (int k = 0; k < rep[l]; k++) src[lines++] = l;
		}
		uint32_t a = g->start + r * g->pitch;
		int yy = y;
		y += lines;
		if (!all && r != crow_old && r != crow_new && !(blinked && v->rowblink[r >> 5] >> (r & 31) & 1)) {
			uint32_t f = a & 0x7fff, e = f + cols - 1;
			if (!(e > 0x7fff ? seen(v, f, 0x7fff) || seen(v, 0, e & 0x7fff) : seen(v, f, e)))
				continue;
		}
		/* the row's cells: which way round, and what the paper is */
		int blinks = 0;
		pack_t kb = { t.base, 0, 32 }, k1 = { t.m1, 0, 32 }, k2 = { t.m2, 0, 32 };
		for (int c = 0; c < cols; c++) {
			const uint8_t *e = vb + 4 * ((a + c) & 0x7fff);
			unsigned chr = e[0], at = e[1], fg = at & 15, bg = g->blink ? at >> 4 & 7 : at >> 4;
			unsigned lf = v->lum16[fg], lb = v->lum16[bg], light, dens;
			t.c[c].at = at;
			t.c[c].glyph = g->font[at >> 3 & 1] + 128 * chr;
			t.c[c].kind = (chr & 0xe0) == 0xc0 ? (g->dup9 ? C_DUP : C_LEFT) : (chr & 0xf0) != 0xb0 ? C_LETTER : chr < 0xb3 ? C_SHADE : C_LEFT;
			if (g->blink && at & 0x80) { blinks = 1; if (!bon) t.c[c].kind = C_EMPTY; }
			if (fg == bg || (lf == lb && !memcmp(v->dac + 3 * dac_index(v, fg), v->dac + 3 * dac_index(v, bg), 3))) { t.c[c].kind = C_EMPTY; light = lb > 31; }
			else light = lf < lb || (lf == lb && lb > 31);
			/* Grey (the EGA's 7) counts as white paper: inverse video is clean black on white. */
			dens = light ? (lb >= 41 ? 0 : lb >= 24 ? 1 : 2) : (lb < 3 ? 0 : lb < 8 ? 1 : 2);
			unsigned w = cw * g->dw, ones = (1u << w) - 1;
			pack(&kb, light ? ones : 0, w);
			pack(&k1, dens == 1 ? ones : 0, w);
			pack(&k2, dens == 2 ? ones : 0, w);
		}
		pack_end(&kb); pack_end(&k1); pack_end(&k2);
		if (blinks) v->rowblink[r >> 5] |= 1u << (r & 31); else v->rowblink[r >> 5] &= ~(1u << (r & 31));

		t.tag[0] = t.tag[1] = t.tag[2] = -1;
		int cc = r == crow ? ccol : -1;
		uint8_t neg = v->opt & VNB_TEXT_NEGATIVE ? 255 : 0;
		static const uint8_t none[MAXW / 8 + 4];
		for (int i = 0; i < lines && yy + i < outh; i++) {
			uint8_t line[MAXW / 8];
			const uint8_t *m = glyph_line(v, g, &t, src[i], cw, cur0, cur1, cc);
			const uint8_t *u = i ? glyph_line(v, g, &t, src[i - 1], cw, cur0, cur1, cc) : none;
			const uint8_t *d = i + 1 < lines ? glyph_line(v, g, &t, src[i + 1], cw, cur0, cur1, cc) : none;
			unsigned p1 = dot_byte(9, yy + i), p2 = dot_byte(1, yy + i), left = 0;
			for (int x = 0; x < n; x++) {
				unsigned b = m[x], near = u[x] | b | d[x] | b << 1 | b >> 1 | left << 7 | (x + 1 < n ? m[x + 1] >> 7 : 0);
				unsigned dots = (t.m1[x] & p1) | (t.m2[x] & p2);
				if (!(v->opt & VNB_NO_HALO)) dots &= ~near;
				line[x] = t.base[x] ^ (b | dots) ^ neg;
				left = b;
			}
			put(v, dst + (y0 + yy + i) * stride + x0, line, n);
		}
		wrote(v, y0 + yy, y0 + yy + lines - 1);
		drew = 1;
	}
	return drew;
}

/* ---- graphics */

/* Black and white dots of one line, as masks: K where a dot is black by its colour, W where it is white. One byte free on
 * each side. */
typedef struct { int y; uint8_t k[MAXW / 8 + 3], w[MAXW / 8 + 3]; } solid_t;

static void solids(const vnbvga_t *v, solid_t *s, int y, uint32_t a, uint32_t planes, int n)
{
	if (s->y == y) return;
	s->y = y;
	memset(s->k, 0, n + 2); memset(s->w, 0, n + 2);
	if (a == NO_LINE) return;
	const uint32_t *p = v->vram + a;
	for (int c = 1; c <= n; c++) {
		uint32_t pl = *p++ & planes;
		if (v->plain_bw) {
			uint32_t o = pl | pl >> 16, e = pl & pl >> 16;
			s->k[c] = ~(o | o >> 8); s->w[c] = e & e >> 8;
		} else { s->k[c] = mux(&v->mblack, pl); s->w[c] = mux(&v->mwhite, pl); }
	}
}

/* 640 x 480 in two colours to 800 x 600: a column is added after every four, a line after every four. An added dot is black
 * only where a black stroke goes on through it: from the dot on its left (above) to the one on its right (below), or on to
 * a diagonal neighbour of that. So strokes one dot wide stay one dot wide, slanted ones do not break, areas stay whole. */
typedef struct {
	uint8_t raw[4][82], wide[2][100];	/* 1 = black here; raw: one byte free on each side */
	int16_t rtag[4], wtag[2];
} enl_t;
static const uint8_t *raw_line(const vnbvga_t *v, const geom_t *g, enl_t *e, int y)
{
	y = y < 0 ? 0 : y >= g->h ? g->h - 1 : y;
	uint8_t *r = e->raw[y & 3];
	if (e->rtag[y & 3] != y) {
		e->rtag[y & 3] = y;
		two_line(v, r + 1, v->vram + g->start + y * g->pitch, 80, g->planes);
		for (int i = 1; i <= 80; i++) r[i] = ~r[i];
		r[0] = r[1] >> 7;
		r[81] = r[80] << 7;		/* the last column goes on to the right */
	}
	return r + 1;
}
static const uint8_t *wide_line(const vnbvga_t *v, const geom_t *g, enl_t *e, int y)
{
	uint8_t *d = e->wide[y & 1];
	if (e->wtag[y & 1] == y) return d;
	e->wtag[y & 1] = y;
	const uint8_t *u = raw_line(v, g, e, y - 1), *k = raw_line(v, g, e, y), *b = raw_line(v, g, e, y + 1);
	int copy = v->opt & VNB_ENL_COPY;
	for (int i = 0; i < 80; i += 4, d += 5) {
		uint32_t w[2] = { 0, 0 };	/* 32 dots to 40 */
		for (int j = i; j < i + 4; j++) {
			unsigned m = k[j], r = m << 1 | k[j + 1] >> 7, ru = u[j] << 1 | u[j + 1] >> 7, rb = b[j] << 1 | b[j + 1] >> 7;
			unsigned add = copy ? m : m & (r | (ru & ~u[j]) | (rb & ~b[j]));
			w[(j - i) >> 1] = w[(j - i) >> 1] << 10 | (m & 0xf0) << 2 | (add & 0x10) << 1 | (m & 15) << 1 | (add & 1);
		}
		d[0] = w[0] >> 12; d[1] = w[0] >> 4; d[2] = w[0] << 4 | w[1] >> 16; d[3] = w[1] >> 8; d[4] = w[1];
	}
	return e->wide[y & 1];
}
static int VNBVGA_HOT enlarged(vnbvga_t *v, const geom_t *g, uint8_t *dst, int dst_h, int stride, int all)
{
	enl_t e;
	uint8_t line[100];
	int drew = 0, o = (dst_h - g->h * 5 / 4) / 2, ch = 0;	/* ch: bit n, line y + 2 - n has changed */

	for (int i = 0; i < 4; i++) e.rtag[i] = -1;
	e.wtag[0] = e.wtag[1] = -1;
	for (int y = -2; y < g->h; y++) {
		uint32_t a = g->start + (y + 2) * g->pitch;
		ch = ch << 1 | (y + 2 < g->h && seen(v, a, a + 79));
		if (y < 0) continue;
		if (all || ch & 14) {		/* the line itself: looks at one above and one below */
			const uint8_t *k = wide_line(v, g, &e, y);
			for (int i = 0; i < 100; i++) line[i] = ~k[i];
			put(v, dst + o * stride, line, 100);
			wrote(v, o, o);
			drew = 1;
		}
		o++;
		if ((y & 3) != 3) continue;
		if (all || ch & 15) {		/* the one added after it: between y and y + 1 */
			const uint8_t *k = wide_line(v, g, &e, y);
			if (v->opt & VNB_ENL_COPY || y == g->h - 1) for (int i = 0; i < 100; i++) line[i] = ~k[i];
			else {
				const uint8_t *d = wide_line(v, g, &e, y + 1);
				for (int i = 0; i < 100; i++) {
					unsigned m = k[i], kl = m >> 1 | (i ? k[i - 1] << 7 : 0), kr = m << 1 | (i < 99 ? k[i + 1] >> 7 : 0);
					unsigned dl = d[i] >> 1 | (i ? d[i - 1] << 7 : 0), dr = d[i] << 1 | (i < 99 ? d[i + 1] >> 7 : 0);
					line[i] = ~(m & (d[i] | (dl & ~kl) | (dr & ~kr)));
				}
			}
			put(v, dst + o * stride, line, 100);
			wrote(v, o, o);
			drew = 1;
		}
		o++;
	}
	return drew;
}

/* ---- 256 colours, a pixel two dots wide on a VGA: games */

/* For each colour 4 x 4 bits: is it white at line y & 3 (the lowest four bits are line 0), dot x & 3 (the highest of the four is dot 0) of the dither matrix */
static void dither256(const vnbvga_t *v, uint16_t *t)
{
	uint8_t from[64];			/* brightness -> how many of the matrix's 16 steps are white */
	uint16_t bits[17];
	for (int l = 0; l < 64; l++) {
		int n = 0;
		if (l > 61) n = 16;
		else if (l > 1) while (n < 16 && l * 16 > n * 63 + 31) n++;
		from[l] = n;
	}
	for (int n = 0; n <= 16; n++) {
		unsigned b = 0;
		for (int i = 0; i < 16; i++) if (bayer4[i >> 2][3 - (i & 3)] < n) b |= 1u << i;
		bits[n] = b;
	}
	for (int i = 0; i < 256; i++) t[i] = bits[from[lum(v->dac + 3 * (i & v->dac_mask))]];
}
/* 4 pixels to 8 dots */
static void VNBVGA_HOT dots2(uint8_t *o, const uint8_t *b, const uint16_t *t, unsigned sh, int n)
{
	for (; n--; b += 4) {
		unsigned p = t[b[0]] >> sh & 12, q = t[b[1]] >> sh & 3;
		p |= q; q = t[b[2]] >> sh & 12;
		*o++ = p << 4 | q | (t[b[3]] >> sh & 3);
	}
}
/* 2 pixels to 5 dots (3 and 2), so that 320 fill 800: 16 pixels to 5 bytes, n times */
static void VNBVGA_HOT dots25(uint8_t *o, const uint8_t *b, const uint16_t *t, unsigned sh, int n)
{
#define N(i, first, dots) (((t[b[i]] >> sh & 15) * 0x11111u) & (((1u << (dots)) - 1) << (20 - (first) - (dots))))
#define TWENTY (N(0, 0, 3) | N(1, 3, 2) | N(2, 5, 3) | N(3, 8, 2) | N(4, 10, 3) | N(5, 13, 2) | N(6, 15, 3) | N(7, 18, 2))
	for (; n--; o += 5) {
		uint32_t x = TWENTY, y;
		b += 8; y = TWENTY; b += 8;
		o[0] = x >> 12; o[1] = x >> 4; o[2] = x << 4 | y >> 16; o[3] = y >> 8; o[4] = y;
	}
#undef TWENTY
#undef N
}
/* The whole width of the panel if g->enlarge (320 pixels -> 800 dots, the scan lines to the panel's height, nearest one), else two dots a pixel in the middle */
static __attribute__((noinline)) int VNBVGA_HOT game_1bpp(vnbvga_t *v, const geom_t *g, uint8_t *dst, int dst_w, int dst_h, int stride, int all)
{
	uint16_t t[256];
	uint8_t line[MAXW / 8 + 4];
	uint32_t buf[MAXW / 8 + 1];
	int w = g->w > dst_w ? dst_w : g->w, h = g->h > dst_h && !g->enlarge ? dst_h : g->h, n = g->enlarge ? dst_w / 8 : w / 8, drew = 0;
	int x0 = g->enlarge ? 0 : (dst_w - w) / 16, y0 = g->enlarge ? 0 : (dst_h - h) / 2, at = 0, err = 0;
	uint32_t words = scan_words(g, g->pan, w);
	scan_t s;

	dither256(v, t);
	all |= g->turned;
	scan_start(g, &s);
	for (int y = 0; y < h; y++, scan_next(g, &s)) {
		int from = at;			/* panel lines of this scan line: at .. from - 1 */
		if (g->enlarge) for (err += dst_h; err >= h; err -= h) at++; else at++;
		uint32_t a = scan_addr(g, &s, words);
		if (from == at || !(all || (a != NO_LINE && seen(v, a, a + words - 1)))) continue;
		const uint8_t *b = a == NO_LINE ? 0 : line256(v, g, a, words, buf) + s.pan;
		for (int k = from; k < at; k++) {
			int l = y0 + k;
			if (a == NO_LINE) memset(line, 0, n);
			else if (g->enlarge) dots25(line, b, t, 4 * (l & 3), 20);
			else dots2(line, b, t, 4 * (l & 3), n);
			put(v, dst + l * stride + x0, line, n);
		}
		wrote(v, y0 + from, y0 + at - 1);
		drew = 1;
	}
	return drew;
}

static __attribute__((noinline)) int VNBVGA_HOT graphics_1bpp(vnbvga_t *v, const geom_t *gp, uint8_t *dst, int dst_w, int dst_h, int stride, int all)
{
	geom_t g = *gp;
	solid_t ring[3];
	scan_t s, sn;
	int drew = 0, x0, y0, n, halo, sh = g.pan;
	uint8_t line[MAXW / 8 + 4];

	if (g.mode == M_256)
		return game_1bpp(v, gp, dst, dst_w, dst_h, stride, all);
	if (g.enlarge)
		return enlarged(v, gp, dst, dst_h, stride, all);
	if (g.w > dst_w) g.w = dst_w;
	if (g.h > dst_h) g.h = dst_h;
	n = g.w / 8;
	x0 = (dst_w - g.w) / 16; y0 = (dst_h - g.h) / 2;
	halo = g.mode == M_PLANAR && g.dw == 1 && !v->two && !v->rule && !(v->opt & (VNB_NO_HALO | VNB_BAYER));
	ring[0].y = ring[1].y = ring[2].y = -1;

	uint32_t words = scan_words(&g, sh, g.w), a[3];	/* the line above, this one, the one below */
	int ch[3];
#define FETCH(i, st, y_) do { a[i] = (y_) < g.h ? scan_addr(&g, st, words) : NO_LINE; \
		ch[i] = a[i] != NO_LINE && seen(v, a[i], a[i] + words - 1); } while (0)
	scan_start(&g, &s);
	sn = s;
	a[0] = NO_LINE; ch[0] = 0;
	FETCH(1, &s, 0);
	for (int y = 0; y < g.h; y++) {
		uint8_t *out = dst + (y0 + y) * stride + x0;
		s = sn;
		scan_next(&g, &sn);
		FETCH(2, &sn, y + 1);
		if (!(all || ch[1] || (halo && (ch[0] || ch[2])))) goto next;
		if (a[1] == NO_LINE) memset(line, 0, n + 1);
		else if (g.mode == M_PLANAR) {
			const uint32_t *p = v->vram + a[1];
			const vnb_mux_t *md = &v->mdots[y & 7];
			int nw = words;
			if (g.dw == 1 && v->two) {
				two_line(v, line, p, nw, g.planes);
			} else if (g.dw == 1 && !halo) {
				uint32_t last = ~*p, o = 0;
				for (int c = 0; c < nw; c++) {
					uint32_t pl = p[c] & g.planes;
					if (pl != last) { last = pl; o = mux(md, pl); }
					line[c] = o;
				}
			} else if (g.dw == 1) {
				solid_t *u = &ring[(y + 2) % 3], *m = &ring[y % 3], *d = &ring[(y + 1) % 3];
				if (y) solids(v, u, y - 1, a[0], g.planes, nw); else { u->y = -1; memset(u->k, 0, nw + 2); memset(u->w, 0, nw + 2); }
				solids(v, m, y, a[1], g.planes, nw);
				solids(v, d, y + 1, a[2], g.planes, nw);
				uint32_t last = ~*p, o = 0;
				for (int c = 0; c < nw; c++) {
					uint32_t pl = p[c] & g.planes;
					if (pl != last) { last = pl; o = mux(md, pl); }
					uint32_t k = m->k[c + 1], w = m->w[c + 1], r = o;
					if ((k & w) != 0 || (k | w) != 255) {	/* some dot here is neither */
						k = k << 1 | k >> 1 | m->k[c] << 7 | m->k[c + 2] >> 7 | u->k[c + 1] | d->k[c + 1];
						w = w << 1 | w >> 1 | m->w[c] << 7 | m->w[c + 2] >> 7 | u->w[c + 1] | d->w[c + 1];
						if (k & 255) r |= k & mux(&v->mlight, pl);
						if (w & 255) r &= ~(w & mux(&v->mdark, pl));
					}
					line[c] = r;
				}
			} else {
				for (int c = 0; c < nw; c++) {		/* a pixel is two dots: four pixels to a byte */
					uint32_t pl = p[c] & g.planes, hi = 0, lo = 0;
					for (int i = 0; i < 4; i++) {
						uint32_t t = twice(pl >> (8 * i) & 255);
						hi |= (t >> 8 & 255) << (8 * i); lo |= (t & 255) << (8 * i);
					}
					line[2 * c] = mux(md, hi); line[2 * c + 1] = mux(md, lo);
				}
			}
			unsigned k = s.pan * g.dw;
			if (k >= 8) { memmove(line, line + 1, n + 1); k -= 8; }
			if (k) for (int c = 0; c < n; c++) line[c] = line[c] << k | line[c + 1] >> (8 - k);
		} else {
			const uint8_t *b = (const uint8_t *)(v->vram + a[1]);
			for (int x = 0; x < g.w; x += 8) {
				unsigned o = 0;
				for (int i = 0; i < 8; i++) {
					unsigned px = (x + i) / g.dw + s.pan, l;
					l = v->lum16[b[4 * (px >> 3) + (px >> 2 & 1)] >> (6 - 2 * (px & 3)) & 3];
					o = o << 1 | (l > 61 || (l > 1 && l * 16 > bayer4[y & 3][i & 3] * 63u + 31));
				}
				line[x / 8] = o;
			}
		}
		put(v, out, line, n);
		wrote(v, y0 + y, y0 + y);
		drew = 1;
next:
		a[0] = a[1]; ch[0] = ch[1];
		a[1] = a[2]; ch[1] = ch[2];
	}
	return drew;
}

/* The flat path: nobody has seen the guest's writes, so all of it is compared with the frame. 15,000 words, both in on-chip RAM on
 * the RP2350; it finds the lines that really changed, which is worth more to the panel's driver than it costs (README). */
static int VNBVGA_HOT flat_1bpp(vnbvga_t *v, uint8_t *dst, int stride)
{
	const uint32_t *s = (const uint32_t *)v->flat_buf;
	uint32_t x = v->opt & VNB_BLACK_IS_1 ? 0xffffffff : 0;
	int drew = 0, words = !(v->opt & VNB_LSB_LEFT) && !(((uintptr_t)dst | stride) & 3);

	for (int y = 0; y < 600; y++, s += 25, dst += stride) {
		uint32_t other = 0, *d = (uint32_t *)dst;
		if (words) for (int i = 0; i < 25; i++) {
			uint32_t w = s[i] ^ x;
			if (w != d[i]) { d[i] = w; other = 1; }
		} else {
			uint8_t line[100];
			put(v, line, (const uint8_t *)s, 100);
			if (memcmp(line, dst, 100)) { memcpy(dst, line, 100); other = 1; }
		}
		if (other) { wrote(v, y, y); drew = 1; }
	}
	return drew;
}

int vnbvga_render_1bpp(vnbvga_t *v, uint8_t *dst, int dst_w, int dst_h, int stride)
{
	geom_t g;
	int all, clear, r = 0, flat;

	if (dst_w > MAXW) dst_w = MAXW;
	/* The screen is off while a program writes the palette registers. If that is what this call happens to see, leave the
	 * picture (and the flags) for the next one, not black and all over again; only a screen that stays off goes black. */
	if (v->ar_index & 0x20 || v->force || dst != v->last_dst) v->blanks = 0;
	else if (v->blanks < 3) { v->blanks++; return 0; }
	/* Take the flags and clear them before the memory is looked at: a write that comes in between is drawn twice, never
	 * missed. Bytes, so that nothing is lost when the CPU's emulation runs on the other core. */
	for (int i = 0; i < VNBVGA_BLOCKS / 32; i++) {
		uint32_t m = 0;
		volatile uint32_t *f = (volatile uint32_t *)(v->dirty + 32 * i);
		for (int j = 0; j < 8; j++)
			if (f[j])
				for (int k = 0; k < 4; k++)
					if (v->dirty[32 * i + 4 * j + k]) { v->dirty[32 * i + 4 * j + k] = 0; m |= 1u << (4 * j + k); }
		v->seen[i] = m;
	}
	__sync_synchronize();
	flat = v->flat_on;		/* after the flags: when the path is left, flat_on goes first and then all flags are set */
	geometry(v, &g);
	all = 0;
	/* the default rule is for the screens of programs, 640 dots and wider; 320 x 200 is games and pictures: patterns */
	g.rule = g.mode == M_PLANAR && g.dw == 1 && !(v->opt & (VNB_DITHER | VNB_BAYER));
	if (g.mode == M_PLANAR && g.rule != v->rule) { v->rule = g.rule; v->force = 1; }
	if (v->pal_touched || v->opt != v->last_opt || v->force) {
		v->pal_touched = 0;
		if (v->opt != v->last_opt) v->force = 1;
		all |= new_palette(v) | v->force | (g.mode == M_256);
	}
	if (g.mode == M_PLANAR) {
		if (v->two_planes != (v->ar[0x12] & 15)) find_two(v);
		g.two = v->two;
		g.enlarge = v->two && v->opt & VNB_ENLARGE && g.dw == 1 && !g.pan && g.w == 640 && dst_w == 800 && g.h * 5 / 4 <= dst_h && g.h % 4 == 0
			&& g.repeat == 1 && g.cga == (g.cga | 3) && g.split >= g.h - 1 && g.start + g.h * g.pitch + 80 <= 0x10000;
	}
	if (g.mode == M_256) g.enlarge = v->opt & VNB_ENLARGE && g.w == 640 && dst_w == 800 && g.h >= 350 && g.h <= dst_h;
	clear = v->force || dst != v->last_dst;
	if (!clear) {				/* another page of the same kind (games turn pages): all lines again, but nothing beside them */
		geom_t was;
		memcpy(&was, v->sig, sizeof was);
		if (g.start != was.start || g.pan != was.pan) { all = 1; was.start = g.start; was.pan = g.pan; }
		clear = memcmp(&g, &was, sizeof g) != 0;
	}
	all |= clear;
	if (g.mode == M_TEXT && v->font_touched) {
		/* the font may still be being loaded: then it is looked at again the next time */
		v->font_touched = v->kind == 0 && (v->wmask & 0x00ff0000);
		all = 1;
	}
	v->last_opt = v->opt;
	v->last_dst = dst;
	memcpy(v->sig, &g, sizeof g);
	v->force = 0;
	v->changed_y0 = v->changed_y1 = -1;
	if (clear) {
		uint8_t black = (v->opt & VNB_BLACK_IS_1 ? 255 : 0) ^ (g.mode == M_TEXT && v->opt & VNB_TEXT_NEGATIVE ? 255 : 0);
		for (int y = 0; y < dst_h; y++) memset(dst + y * stride, black, (dst_w + 7) / 8);
		wrote(v, 0, dst_h - 1);
		r = 1;
	}
	if (g.mode == M_TEXT) r |= text_1bpp(v, &g, dst, dst_w, dst_h, stride, all);
	else if (flat && g.mode == M_PLANAR && g.w == 800 && g.h == 600 && g.pitch == 100) r |= flat_1bpp(v, dst, stride);
	else if (g.mode != M_BLANK) r |= graphics_1bpp(v, &g, dst, dst_w, dst_h, stride, all);
	return r;
}

#ifdef VNB_GREY
#include "vnbgrey.inc"		/* colour pictures as grey levels */
#endif
