/* opl2.c : see opl2.h. The way of the chip: a phase counter gives a place in a table with the logarithm of a sine; the envelope, a logarithm
 * too, is added; a table of powers turns the sum into a sample. The modulator's sample is added to the carrier's phase.
 * Not as in the chip: any sample rate (phases and envelopes advance by the time gone), and what changes slowly is worked out less often than
 * once a sample: envelopes every 8 samples (2 while they move fast), vibrato and tremolo at every call. */
#include <string.h>
#include "opl2.h"
#include "opl2_tab.h"

#ifndef OPL_HOT				/* the board puts what runs for every sample into on-chip RAM */
#define OPL_HOT
#endif
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
#define INLINE static inline __attribute__((always_inline))

enum { OFF, ATTACK, DECAY, SUSTAIN, RELEASE };
#define DEAD 416			/* 78 dB down: the powers' table gives 0 for every phase */
#define QUIET 0xd00			/* a logarithm that gives 0 */
typedef struct {
	u32 ph, inc;			/* place in the wave, all 32 bits = once round */
	u32 ecnt, einc;			/* envelope steps, 24 bits of fraction: sum, a sample */
	u16 env, tl, sl;		/* 1/512 of 96 dB: envelope; total level with key scaling; sustain level */
	u8 st, key;			/* key: bit 0 the channel's, bit 1 the rhythm register's */
	u8 am, vib, hold, mul2, ar, dr, rr, wave;
} op_t;
typedef struct { u16 fnum; u8 block, con; u16 fbm; int h0, h1; } ch_t;
static struct {
	op_t op[9][2];			/* [channel][0 modulator, 1 carrier] */
	ch_t ch[9];
	u32 phase_k, env_k;		/* the chip's samples in one of ours: 13 and 24 bits of fraction */
	u32 lfo;			/* the chip's samples, 8 bits of fraction, for vibrato and tremolo */
	u32 lfo_k;
	u32 noise;
	u8 rhythm, deep, wse, nsel;	/* deep: bit 0 vibrato, bit 1 tremolo */
} Y;
static u16 wave[1024 + 256];		/* the sine all round: logarithm, bit 15 = negative; behind it the powers */
uint8_t opl_reg[256];
static const u8 mul_tab[16] = { 1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30 };	/* twice the factor */
static const u8 ksl_tab[16] = { 0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64 };	/* 0.75 dB, highest octave */
static const u8 ksl_sh[4] = { 9, 1, 2, 0 };	/* none, 3, 1.5, 6 dB an octave */

/* ---- what follows from the registers */
static u32 inc_of(const op_t *o, u32 fnum, int block)	/* fnum * 2^(block - 20) * 49716 Hz, times the factor */
{
	return (u32)((u64)((fnum << block) * o->mul2 >> 2) * Y.phase_k);
}
static const u8 slot[9] = { 0, 1, 2, 8, 9, 10, 16, 17, 18 };		/* register of a channel's first operator; the second is 3 on */
static void rate(int c, op_t *o)	/* the envelope's steps a sample in its present state */
{
	const ch_t *h = &Y.ch[c];
	int r = o->st == ATTACK ? o->ar : o->st == DECAY ? o->dr : o->st == RELEASE || (o->st == SUSTAIN && !o->hold) ? o->rr : 0;
	o->einc = 0;
	if (!r) return;
	int i = o - Y.op[c];
	int kc = h->block << 1 | (h->fnum >> (Y.nsel ? 8 : 9) & 1);
	r = 4 * r + (opl_reg[0x20 + slot[c] + 3 * i] & 0x10 ? kc : kc >> 2);
	if (r > 60) r = 60;
	o->einc = (4 + (r & 3)) * Y.env_k >> (15 - (r >> 2));
}
static void fresh(int c, op_t *o)	/* all of an operator */
{
	const ch_t *h = &Y.ch[c];
	int s = slot[c] + 3 * (o - Y.op[c]);
	u8 a = opl_reg[0x20 + s], l = opl_reg[0x40 + s], d = opl_reg[0x60 + s], r = opl_reg[0x80 + s];
	o->am = a >> 7; o->vib = a >> 6 & 1; o->hold = a >> 5 & 1; o->mul2 = mul_tab[a & 15];
	o->ar = d >> 4; o->dr = d & 15; o->rr = r & 15;
	o->sl = r >> 4 == 15 ? 31 << 4 : r >> 4 << 4;
	int k = ksl_tab[h->fnum >> 6] * 4 - (8 - h->block) * 32;
	o->tl = (l & 63) * 4 + (k > 0 ? k >> ksl_sh[l >> 6] : 0);
	o->wave = Y.wse ? opl_reg[0xe0 + s] & 3 : 0;
	o->inc = inc_of(o, h->fnum, h->block);
	if (o->st == SUSTAIN && !o->hold) o->st = RELEASE;
	rate(c, o);
}
static void key(int c, int i, int bit, int on)
{
	op_t *o = &Y.op[c][i];
	u8 k = on ? o->key | bit : o->key & ~bit;
	if (!o->key == !k) { o->key = k; return; }
	o->key = k;
	if (k) {
		o->ph = 0; o->ecnt = 0; o->st = ATTACK;
		rate(c, o);
		if (o->ar && o->einc >= 4 * Y.env_k) { o->env = 0; o->st = DECAY; rate(c, o); }	/* the four fastest: at once */
	} else if (o->st != OFF) { o->st = RELEASE; rate(c, o); }
}
void opl_write(uint8_t reg, uint8_t v)
{
	u8 old = opl_reg[reg];
	opl_reg[reg] = v;
	if (reg < 0x20) {
		if (reg == 8) Y.nsel = v >> 6 & 1; else if (reg == 1) Y.wse = v >> 5 & 1; else return;
		if (old != v) for (int c = 0; c < 9; c++) { fresh(c, &Y.op[c][0]); fresh(c, &Y.op[c][1]); }
		return;
	}
	if (reg < 0xa0 || reg >= 0xe0) {
		int s = reg & 31;
		if (s >= 0x16 || (s & 7) >= 6 || old == v) return;
		int c = (s >> 3) * 3 + (s & 7) % 3;
		fresh(c, &Y.op[c][(s & 7) >= 3]);
		return;
	}
	if (reg == 0xbd) {
		u8 r = v & 0x20 ? v & 0x1f : 0;
		Y.deep = v >> 6; Y.rhythm = v >> 5 & 1;
		key(6, 0, 2, r & 16); key(6, 1, 2, r & 16); key(7, 1, 2, r & 8); key(8, 0, 2, r & 4); key(8, 1, 2, r & 2); key(7, 0, 2, r & 1);
		return;
	}
	int c = reg & 15;
	if (c > 8 || reg >= 0xd0) return;
	ch_t *h = &Y.ch[c];
	if (reg >= 0xc0) { h->con = v & 1; h->fbm = v >> 1 & 7 ? 1 << (v >> 1 & 7) : 0; return; }
	if (old != v) {
		h->fnum = opl_reg[0xa0 + c] | (opl_reg[0xb0 + c] & 3) << 8;
		h->block = opl_reg[0xb0 + c] >> 2 & 7;
		fresh(c, &Y.op[c][0]); fresh(c, &Y.op[c][1]);
	}
	if (reg >= 0xb0) { key(c, 0, 1, v & 0x20); key(c, 1, 1, v & 0x20); }
}
void opl_init(uint32_t millihz)
{
	memset(&Y, 0, sizeof Y); memset(opl_reg, 0, sizeof opl_reg);
	u64 clk = 3579545000ull / 72;		/* thousandths of a Hz */
	Y.phase_k = ((clk << 13) + millihz / 2) / millihz;
	Y.env_k = ((clk << 24) + millihz / 2) / millihz;
	Y.lfo_k = ((clk << 8) + millihz / 2) / millihz;
	Y.noise = 1;
	for (int i = 0; i < 1024; i++) wave[i] = logsin[i & 256 ? 255 - (i & 255) : i & 255] | (i & 512) << 6;
	memcpy(wave + 1024, expo, sizeof expo);
	for (int c = 0; c < 9; c++) for (int i = 0; i < 2; i++) { Y.op[c][i].env = 511; fresh(c, &Y.op[c][i]); }
}
/* nothing to be heard, and nothing that moves: many instruments leave a first operator without release that way */
INLINE int asleep(int c) { const op_t *o = Y.op[c]; return o[1].st == OFF && (o[0].st == OFF || (!o[0].einc && !Y.ch[c].con)); }
int opl_voices(void)
{
	int n = 0;
	for (int c = 0; c < 9; c++) n += Y.rhythm && c > 6 ? Y.op[c][0].st != OFF || Y.op[c][1].st != OFF : !asleep(c);
	return n;
}

/* ---- samples */
static void OPL_HOT env_go(int c, op_t *o, int n)
{
	u32 k = o->ecnt + o->einc * n, s = k >> 24;
	o->ecnt = k & 0xffffff;
	if (!s) { if (o->st != DECAY || o->env < o->sl) return; }
	if (o->st == ATTACK) {
		int e = o->env;
		while (s-- && e) e += ~e >> 3;
		o->env = e;
		if (e) return;
		o->st = DECAY;
	} else {
		u32 e = o->env + s;
		if (o->st == DECAY) {
			o->env = e;
			if (e < o->sl) return;
			o->st = o->hold ? SUSTAIN : RELEASE;
		} else {
			o->env = e > 511 ? 511 : e;
			if (e < 511) return;
			o->st = OFF;
		}
	}
	rate(c, o);
}
INLINE int fast(const op_t *o) { return o->einc > (o->st == ATTACK ? 1u << 21 : 1u << 24); }

/* the four forms: sine, its upper half, both halves up, the rising quarters: what of the sine is left out, and which bits of the place count */
#define MUTE(f) ((f) & 1 ? (f) == 1 ? 512u : 256u : 0u)
#define KEEP(f) ((f) < 2 ? 1023u : 1023u >> ((f) - 1))
INLINE int sample(const u16 *w, u32 i, u32 att, u32 mute, u32 keep)
{
	u32 e = i & mute ? QUIET : w[i & keep];
	u32 l = e + att;
	int v = w[1024 + (l & 255)] >> (l >> 8 & 31);
	return v ^ -(int)(e >> 15);
}
INLINE void run(op_t *o, ch_t *h, int32_t *mix, int n, u32 a1, u32 a2, int con, int general)
{
	const u16 *w = wave;
	u32 p1 = o[0].ph, p2 = o[1].ph, i1 = o[0].inc, i2 = o[1].inc;
	int h0 = h->h0, h1 = h->h1, fbm = h->fbm;
	const u32 m1 = general ? MUTE(o[0].wave) : 0, m2 = general ? MUTE(o[1].wave) : 0, k1 = general ? KEEP(o[0].wave) : 1023, k2 = general ? KEEP(o[1].wave) : 1023;
	int32_t *end = mix + n;
	do {
		int x = sample(w, (p1 >> 22) + ((h0 + h1) * fbm >> 9), a1, m1, k1);
		h0 = h1; h1 = x; p1 += i1;
		int y = sample(w, (p2 >> 22) + (con ? 0 : x), a2, m2, k2);
		p2 += i2;
		*mix++ += con ? x + y : y;
	} while (mix < end);
	o[0].ph = p1; o[1].ph = p2; h->h0 = h0; h->h1 = h1;
}
INLINE u32 level(const op_t *o, u32 trem) { u32 a = o->env + o->tl + (o->am ? trem : 0); return a > 511 ? 511 : a; }

static void OPL_HOT channel(int c, int32_t *mix, int n, u32 trem, int bass)	/* bass: the bass drum, whose first operator is never heard itself */
{
	op_t *o = Y.op[c]; ch_t *h = &Y.ch[c];
	while (n > 0) {
		int k = fast(o) || fast(o + 1) ? 2 : 8;
		if (k > n) k = n;
		u32 a1 = level(o, trem), a2 = level(o + 1, trem);
		if (a2 >= DEAD && (!h->con || bass || a1 >= DEAD)) {
			o[0].ph += k * o[0].inc; o[1].ph += k * o[1].inc;	/* nothing to be heard */
			if (o[0].st == OFF) h->h0 = h->h1 = 0;
		} else if (o[0].wave | o[1].wave) {
			if (!h->con) run(o, h, mix, k, a1 << 3, a2 << 3, 0, 1);
			else run(o, h, mix, k, bass ? QUIET : a1 << 3, a2 << 3, 1, 1);
		} else if (!h->con) run(o, h, mix, k, a1 << 3, a2 << 3, 0, 0);
		else run(o, h, mix, k, bass ? QUIET : a1 << 3, a2 << 3, 1, 0);
		if (o[0].einc || o[0].st == DECAY) env_go(c, o, k);
		if (o[1].einc || o[1].st == DECAY) env_go(c, o + 1, k);
		mix += k; n -= k;
	}
}
/* channels 7 and 8 in rhythm mode: four sounds of one operator each, three of them from mixed-up bits of two phases and from noise */
static void OPL_HOT drums(int32_t *mix, int n, u32 trem)
{
	op_t *hh = &Y.op[7][0], *sd = &Y.op[7][1], *tt = &Y.op[8][0], *cy = &Y.op[8][1];
	const u16 *w = wave;
	while (n > 0) {
		int k = n > 4 ? 4 : n;
		u32 ah = level(hh, trem) << 3, as = level(sd, trem) << 3, at = level(tt, trem) << 3, ac = level(cy, trem) << 3, z = Y.noise;
		for (int i = 0; i < k; i++) {
			u32 h = hh->ph >> 22, t = cy->ph >> 22, r = z & 1;
			u32 x = ((h >> 2 ^ h >> 7) | (h >> 3 ^ t >> 5) | (t >> 3 ^ t >> 5)) & 1;
			int s = 0;
			if (ah < DEAD << 3) s += sample(w, x << 9 | (x ^ r ? 0xd0 : 0x34), ah, MUTE(hh->wave), KEEP(hh->wave));
			if (as < DEAD << 3) s += sample(w, (h >> 8 & 1) << 9 | ((h >> 8 & 1) ^ r) << 8, as, MUTE(sd->wave), KEEP(sd->wave));
			if (at < DEAD << 3) s += sample(w, tt->ph >> 22, at, MUTE(tt->wave), KEEP(tt->wave));
			if (ac < DEAD << 3) s += sample(w, x << 9 | 0x80, ac, MUTE(cy->wave), KEEP(cy->wave));
			mix[i] += 2 * s;
			hh->ph += hh->inc; tt->ph += tt->inc; cy->ph += cy->inc;
			z = z >> 1 | ((z ^ z >> 14) & 1) << 22;
		}
		Y.noise = z;
		env_go(7, hh, k); env_go(7, sd, k); env_go(8, tt, k); env_go(8, cy, k);
		mix += k; n -= k;
	}
}
static void vibrato(int c, int v)	/* 7 or 14 cents, eight places up and down */
{
	const ch_t *h = &Y.ch[c];
	int d = v & 3 ? h->fnum >> 7 >> (v & 1) : 0;
	if (!(Y.deep & 1)) d >>= 1;
	if (v & 4) d = -d;
	for (int i = 0; i < 2; i++) { op_t *o = &Y.op[c][i]; if (o->vib) o->inc = inc_of(o, h->fnum + d, h->block); }
}
int OPL_HOT opl_render(int32_t *mix, int n)
{
	int some = 0;
	Y.lfo += Y.lfo_k * n;
	if (Y.lfo >= 1720320u << 8) Y.lfo -= 1720320u << 8;		/* 128 rounds of the tremolo, 210 of the vibrato */
	u32 t = Y.lfo >> 14, v = Y.lfo >> 18 & 7, trem;
	t %= 210; if (t >= 105) t = 210 - t;
	trem = Y.deep & 2 ? t >> 2 : t >> 4;				/* 4.8 or 1 dB */
	for (int c = 0; c < 9; c++) {
		op_t *o = Y.op[c];
		if (c == 7 && Y.rhythm) {
			if (o[0].st | o[1].st | o[2].st | o[3].st) { vibrato(7, v); vibrato(8, v); drums(mix, n, trem); some = 1; }
			break;
		}
		if (asleep(c)) continue;
		some = 1;
		if (o[0].vib | o[1].vib) vibrato(c, v);
		if (c == 6 && Y.rhythm) {
			static int32_t bd[OPL_CHUNK];
			memset(bd, 0, n * sizeof *bd);
			channel(6, bd, n, trem, 1);
			for (int i = 0; i < n; i++) mix[i] += 2 * bd[i];
		} else channel(c, mix, n, trem, 0);
	}
	return some;
}
