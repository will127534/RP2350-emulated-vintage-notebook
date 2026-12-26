/* fpugen.h: the FPU test vectors, made on a computer with an x86 processor (realfpu.c) and written into the file with the real x87's answers; fputest.c
 * reads them there (two compilers need not call the random numbers in the same order). Vector i of group g depends on g, i and
 * the seed only.
 *
 * A vector: FRSTOR of a complete state, the instruction(s) under test, (MOV [ax],EAX,) FNSAVE of the complete state.
 * 32-bit code; memory operands are [disp32] into a block of 128 bytes. */
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
typedef struct {
	uint8_t img[108];		/* FRSTOR image, 32-bit protected layout */
	uint8_t mem[128];
	uint8_t code[64];		/* memory operands: the four address bytes are 0 and listed in fix[] */
	uint8_t len, nfix, nins, fix[8];
	uint8_t kind;			/* index of the name, for the statistics: first byte & 7 << 8 | modrm in op */
	uint16_t op;
} Vec;
enum { NW = 54 + 64 + 2 };		/* the answer in words: state, memory, AX, fault */

static uint64_t rs;
static uint32_t rn(void) { rs = rs * 6364136223846793005ull + 1442695040888963407ull; uint32_t x = (uint32_t)(((rs >> 18) ^ rs) >> 27), r = (uint32_t)(rs >> 59); return x >> r | x << (-(int)r & 31); }
static uint32_t rk(uint32_t n) { return rn() % n; }
static uint64_t rn64(void) { uint64_t a = rn(); return a << 32 | rn(); }

static uint64_t rmant(void)		/* a significand with its top bit set, often one that matters for rounding */
{
	uint64_t t = 1ull << 63, m = rn64() | t;
	switch (rk(12)) {
	case 0: return t;
	case 1: return ~0ull;
	case 2: return t | 1ull << rk(63);
	case 3: return ~0ull ^ 1ull << rk(63);
	case 4: return (m & ~0x7ffull) | 0x400;			/* half way for 53 bits */
	case 5: return (m & ~0x7ffull) | (0x3ff + rk(3));
	case 6: return (m & ~0xffffffffffull) | 0x8000000000ull;	/* for 24 */
	case 7: return (m & ~0xffffffffffull) | (0x7fffffffffull + rk(3));
	case 8: return ~0ull << rk(64);
	case 9: return ~0ull << (63 - rk(20)) | t;
	default: return m;
	}
}
typedef struct { uint64_t m; uint16_t se; } R80;
static R80 mk(uint32_t s, uint32_t e, uint64_t m) { R80 r; r.m = m; r.se = (uint16_t)(s << 15 | (e & 0x7fff)); return r; }
static R80 special(void)
{
	uint32_t s = rk(2);
	uint64_t t = 1ull << 63, m = rn64();
	switch (rk(13)) {
	case 0: case 1: return mk(s, 0, 0);
	case 2: case 3: return mk(s, 0x7fff, t);			/* infinity */
	case 4: return mk(s, 0x7fff, t | 1ull << 62 | (rk(3) ? m >> rk(60) >> 2 : 0));	/* quiet NaN */
	case 5: return mk(s, 0x7fff, t | (m >> 2 >> rk(50)) | 1);	/* signalling */
	case 6: return mk(s, 0, (m >> 1 >> rk(62)) | 1);		/* denormal */
	case 7: return mk(s, 0, t | (rk(2) ? m : 0));			/* pseudo-denormal */
	case 8: return mk(s, 1 + rk(0x7ffe), m >> 1);			/* unnormal */
	case 9: return mk(s, 0x7fff, rk(2) ? m >> 1 : 0);		/* pseudo-NaN, pseudo-infinity */
	case 10: return mk(s, 1 + rk(3), rmant());			/* smallest normal numbers */
	case 11: return mk(s, 0x7ffe - rk(3), rmant());		/* largest */
	default: return mk(s, 0x3fff, t);				/* one */
	}
}
static uint32_t spec_pct = 25;
static R80 r80(void)
{
	if (rk(100) < spec_pct) return special();
	switch (rk(8)) {
	case 0: return mk(rk(2), 1 + rk(0x7ffe), rmant());
	case 1: { uint32_t k = rk(63); uint64_t v = (uint64_t)rn64() >> k | 1; int n = 0; while (!(v >> 63)) { v <<= 1; n++; } return mk(rk(2), 0x3fff + 63 - n, v); }	/* whole */
	case 2: return mk(rk(2), 0x3fff - 1 - rk(40), rmant());
	default: return mk(rk(2), 0x3fff - 20 + rk(84), rmant());
	}
}
static R80 near80(R80 a)			/* something related to a */
{
	uint32_t e = a.se & 0x7fff, s = a.se >> 15;
	switch (rk(8)) {
	case 0: return a;
	case 1: a.se ^= 0x8000; return a;
	case 2: a.m += rk(5) - 2; a.m |= 1ull << 63; return a;
	case 3: a.m += rk(5) - 2; a.m |= 1ull << 63; a.se ^= 0x8000; return a;
	case 4: return mk(rk(2), e + rk(133) - 66, rmant());
	case 5: return mk(s ^ 1, e + rk(5) - 2, rmant());
	case 6: return mk(rk(2), 0x3fff + (0x3fff - e) + (rk(2) ? 0x3fff : -0x3fff) + rk(5) - 2, rmant());	/* product near an end of the range */
	default: return mk(rk(2), e + (rk(2) ? 0x3fff : 0x4001) + rk(140), rmant());	/* quotient */
	}
}
static void setr(Vec *v, int i, R80 r) { memcpy(v->img + 28 + 10 * i, &r.m, 8); memcpy(v->img + 36 + 10 * i, &r.se, 2); }
static uint32_t masks_pct = 60;
static void state(Vec *v)
{
	uint32_t cw = rk(100) < masks_pct ? 0x3f : rk(64), sw, tw = 0, top = rk(8);
	uint32_t filled = rk(20) == 0 ? rn() & 255 : rk(20) < 18 ? 0x3f : rk(2) ? 0xff : 0;	/* by ST number */
	cw |= 0x40 | (rk(2) ? 3 : rk(4)) << 8 | (rk(2) ? 0 : rk(4)) << 10 | (rk(9) == 0) << 12;
	sw = (rn() & 0x4700) | top << 11 | (rk(4) == 0 ? rn() & cw & 0x3f : 0);
	for (int i = 0; i < 8; i++) { R80 r = r80(); setr(v, i, r); tw |= (filled >> i & 1 ? rk(3) : 3) << (((top + i) & 7) * 2); }
	memset(v->img, 0xff, 28);
	v->img[0] = cw; v->img[1] = cw >> 8; v->img[4] = sw; v->img[5] = sw >> 8; v->img[8] = tw; v->img[9] = tw >> 8;
	memset(v->img + 12, 0, 12); v->img[24] = v->img[25] = 0;
}
static R80 getr(Vec *v, int i) { R80 r; memcpy(&r.m, v->img + 28 + 10 * i, 8); memcpy(&r.se, v->img + 36 + 10 * i, 2); return r; }
static void ins(Vec *v, uint32_t b0, uint32_t m)	/* register form */
{
	v->code[v->len++] = b0; v->code[v->len++] = m; v->op = (b0 & 7) << 8 | m; v->nins++;
}
static void insm(Vec *v, uint32_t b0, uint32_t g)	/* memory form */
{
	v->code[v->len++] = b0; v->code[v->len++] = g << 3 | 5; v->fix[v->nfix++] = v->len;
	memset(v->code + v->len, 0, 4); v->len += 4;
	v->op = (b0 & 7) << 8 | (g << 3 | 5); v->nins++;
}
static uint32_t r32bits(void)
{
	uint32_t s = rn() & 0x80000000u, m = rn() & 0x7fffff;
	switch (rk(10)) {
	case 0: return s; case 1: return s | 0x7f800000; case 2: return s | 0x7fc00000 | m; case 3: return s | 0x7f800000 | (m & 0x3fffff) | 1;
	case 4: return s | m >> rk(23) | 1; case 5: return s | 0x3f800000; case 6: return s | rk(254) + 1 << 23 | (rk(2) ? 0x7fffff : 0);
	default: return s | (127 - 20 + rk(40)) << 23 | m; }
}
static uint64_t r64bits(void)
{
	uint64_t s = rn64() & 1ull << 63, m = rn64() >> 12, i = 0x7ffull << 52;
	switch (rk(10)) {
	case 0: return s; case 1: return s | i; case 2: return s | i | 1ull << 51 | m; case 3: return s | i | (m >> 1) | 1;
	case 4: return s | m >> rk(52) | 1; case 5: return s | 0x3ffull << 52; case 6: return s | (uint64_t)(rk(2046) + 1) << 52 | (rk(2) ? ~0ull >> 12 : 0);
	default: return s | (uint64_t)(1023 - 40 + rk(80)) << 52 | m; }
}
static void memval(Vec *v, uint32_t b0, uint32_t g)	/* a fitting operand for a load */
{
	for (int i = 0; i < 128; i += 4) { uint32_t x = rn(); memcpy(v->mem + i, &x, 4); }
	uint32_t op = b0 & 7, a; uint64_t q;
	if (op == 0 || (op == 1 && g == 0)) { a = r32bits(); memcpy(v->mem, &a, 4); }
	else if (op == 4 || (op == 5 && g == 0)) { q = r64bits(); memcpy(v->mem, &q, 8); }
	else if (op == 3 && g == 5) { R80 r = r80(); memcpy(v->mem, &r.m, 8); memcpy(v->mem + 8, &r.se, 2); }
	else if (op == 7 && g == 4) { for (int i = 0; i < 9; i++) v->mem[i] = rk(10) << 4 | rk(10); for (int i = 9 - rk(10); i < 9; i++) v->mem[i] = 0; v->mem[9] = rk(2) << 7; }
	else if (rk(3) == 0) { q = rk(2) ? (uint64_t)(int64_t)((int)rk(5) - 2) : 1ull << 63 >> (rk(3) * 16); memcpy(v->mem, &q, 8); }
}
static const char *gname[] = { "arith", "arithmem", "compare", "load", "store", "misc", "sqrt", "prem", "trig", "atan", "log", "2xm1", "control", "pending", "sequence", "tiny" };
enum { NG = 16 };
static R80 around(int lo, int hi) { return mk(rk(2), 0x3fff + lo + rk(hi - lo + 1), rk(3) ? rn64() | 1ull << 63 : rmant()); }

static void gen(Vec *v, uint32_t g, uint32_t i, uint32_t seed)
{
	static const uint8_t ar[6] = { 0, 1, 4, 5, 6, 7 };
	uint32_t k, r, b;
	rs = ((uint64_t)(g * 77 + 1) << 40) + (uint64_t)seed * 1000003 + i * 0x9e3779b97f4a7c15ull; rn(); rn();
	memset(v, 0, sizeof *v);
	spec_pct = g == 14 ? 10 : 25;
	state(v);
	for (int q = 0; q < 128; q++) v->mem[q] = 0x5a;
	switch (g) {
	case 0:
		if (rk(2)) setr(v, k = 1 + rk(7), near80(getr(v, 0))); else k = rk(8);
		ins(v, "\xd8\xdc\xde"[rk(3)] & 255, 0xc0 | ar[rk(6)] << 3 | k); return;
	case 1:
		b = 0xd8 + 2 * rk(4); r = ar[rk(6)]; memval(v, b, r); insm(v, b, r); return;
	case 2:
		if (rk(2)) setr(v, k = 1 + rk(3), near80(getr(v, 0))); else k = rk(8);
		switch (rk(6)) {
		case 0: ins(v, 0xd8, 0xd0 | rk(2) << 3 | k); return;
		case 1: ins(v, 0xdd, 0xe0 | rk(2) << 3 | k); return;
		case 2: ins(v, rk(2) ? 0xde : 0xda, 0); v->code[1] = v->code[0] == 0xde ? 0xd9 : 0xe9; v->op |= v->code[1]; return;
		case 3: ins(v, 0xd9, rk(2) ? 0xe4 : 0xe5); return;
		default: b = 0xd8 + 2 * rk(4); r = 2 + rk(2); memval(v, b, r); insm(v, b, r); return;
		}
	case 3: {
		static const uint8_t t[8][2] = { { 0xd9, 0 }, { 0xdd, 0 }, { 0xdb, 0 }, { 0xdf, 0 }, { 0xdf, 5 }, { 0xdb, 5 }, { 0xdf, 4 }, { 0xdf, 4 } };
		k = rk(10);
		if (k < 8) { memval(v, t[k][0], t[k][1]); insm(v, t[k][0], t[k][1]); }
		else if (k == 8) ins(v, 0xd9, 0xe8 + rk(7)); else ins(v, 0xd9, 0xc0 + rk(8));
		return; }
	case 4: {
		static const uint8_t t[12][2] = { { 0xd9, 2 }, { 0xd9, 3 }, { 0xdd, 2 }, { 0xdd, 3 }, { 0xdb, 2 }, { 0xdb, 3 }, { 0xdf, 2 }, { 0xdf, 3 }, { 0xdf, 7 }, { 0xdb, 7 }, { 0xdf, 6 }, { 0xdf, 6 } };
		k = rk(13);
		if (k == 12) { ins(v, 0xdd, 0xd0 + rk(16)); return; }
		if (rk(3)) {			/* near the edges of the format */
			static const short ed[] = { -126, -150, 127, 128, -1022, -1075, 1023, 1024, 15, 31, 63, 59, -1, 0 };
			int e = k < 2 ? ed[rk(4)] : k < 4 ? ed[4 + rk(4)] : ed[8 + rk(6)];
			setr(v, 0, mk(rk(2), 0x3fff + e + rk(5) - 2, rmant()));
			if (k >= 4 && rk(2)) { uint32_t w = k < 6 ? 31 : k < 8 ? 15 : 63; setr(v, 0, mk(rk(2), 0x3fff + w - 1, ~0ull << (rk(3) + (w < 63 ? 62 - w : 0)))); }
		}
		insm(v, t[k][0], t[k][1]); return; }
	case 5: {
		static const uint8_t t[] = { 0xe0, 0xe1, 0xf4, 0xf6, 0xf7, 0xfc, 0xfc, 0xfd, 0xfd, 0xd0 };
		k = rk(14);
		if (k == 13) { ins(v, 0xdd, 0xc0 + rk(8)); return; }
		if (k >= 10) { ins(v, 0xd9, 0xc8 + rk(8)); return; }
		if (t[k] == 0xfd && rk(4)) setr(v, 1, rk(3) ? around(0, 14) : around(-3, 17));
		if (t[k] == 0xfc && rk(4)) setr(v, 0, around(-3, 64));
		ins(v, 0xd9, t[k]); return; }
	case 6: ins(v, 0xd9, 0xfa); if (rk(8)) { R80 x = getr(v, 0); x.se &= 0x7fff; if (rk(5) == 0) { uint64_t q = rn() | 0x80000000u; x.m = q * q; if (!(x.m >> 63)) { x.m <<= 1; } } setr(v, 0, x); } return;
	case 7:
		if (rk(4)) { R80 x = getr(v, 0); setr(v, 1, mk(rk(2), (x.se & 0x7fff) - (rk(3) ? rk(70) : rk(5000)) + 2, rmant())); }
		ins(v, 0xd9, rk(2) ? 0xf8 : 0xf5); return;
	case 8:
		if (rk(8)) setr(v, 0, rk(4) ? around(-12, 6) : around(-70, 64));
		k = rk(4); ins(v, 0xd9, "\xf2\xfb\xfe\xff"[k] & 255); return;
	case 9:
		if (rk(8)) { R80 x = around(-20, 20); setr(v, 0, x); setr(v, 1, mk(rk(2), (x.se & 0x7fff) + rk(3) * rk(12) - 8, rn64() | 1ull << 63)); }
		ins(v, 0xd9, 0xf3); return;
	case 10:
		k = rk(2);
		if (rk(8)) {
			R80 x = k ? around(-70, -3) : rk(3) ? around(-3, 3) : around(-16000, 16000);
			if (!k) x.se &= 0x7fff;
			if (!k && rk(4) == 0) { x.se = 0x3fff; x.m = 1ull << 63 | rn64() >> (1 + rk(60)); if (rk(2)) { x.se--; x.m = ~x.m | 1ull << 63; } }
			setr(v, 0, x); setr(v, 1, rk(3) ? around(-10, 10) : mk(rk(2), 0x3fff, 1ull << 63));
		}
		ins(v, 0xd9, k ? 0xf9 : 0xf1); return;
	case 11: if (rk(8)) setr(v, 0, rk(3) ? around(-6, -1) : around(-70, -1)); ins(v, 0xd9, 0xf0); return;
	case 12: {
		k = rk(15);
		for (int q = 0; q < 128; q++) v->mem[q] = rn();
		if (k > 10) {		/* 16-bit layout of the environment: prefix 66 */
			v->code[v->len++] = 0x66;
			if (k == 11) insm(v, 0xd9, 6); else if (k == 12) insm(v, 0xdd, 6);
			else {
				Vec w; memcpy(&w, v, sizeof w); state(&w);
				for (int q = 0; q < 7; q++) { v->mem[2 * q] = w.img[4 * q]; v->mem[2 * q + 1] = w.img[4 * q + 1]; }
				memcpy(v->mem + 14, w.img + 28, 80); v->mem[2] = rn();
				insm(v, k == 13 ? 0xd9 : 0xdd, 4);
			}
			return;
		}
		switch (k) {
		case 0: insm(v, 0xd9, 7); return; case 1: insm(v, 0xdd, 7); return; case 2: ins(v, 0xdf, 0xe0); return;
		case 3: ins(v, 0xdb, 0xe2); return; case 4: ins(v, 0xdb, 0xe3); return; case 5: insm(v, 0xd9, 6); return;
		case 6: insm(v, 0xdd, 6); return; case 7: insm(v, 0xd9, 5); return;
		case 8: { Vec w; memcpy(&w, v, sizeof w); state(&w); memcpy(v->mem, w.img, 28); v->mem[4] = rn(); insm(v, 0xd9, 4); return; }
		case 9: { Vec w; memcpy(&w, v, sizeof w); state(&w); memcpy(v->mem, w.img, 108); v->mem[4] = rn(); insm(v, 0xdd, 4); return; }
		default: insm(v, 0xd9, 5); ins(v, 0xdf, 0xe0); return;
		} }
	case 13:			/* an error is waiting: the next instruction that waits must raise it, the others must not */
		v->img[4] = rn(); v->img[0] = (rn() & 0x3f) | 0x40;
		switch (rk(9)) {
		case 0: insm(v, 0xd9, 7); return; case 1: insm(v, 0xdd, 7); return; case 2: ins(v, 0xdf, 0xe0); return; case 3: ins(v, 0xdb, 0xe2); return;
		case 4: ins(v, 0xdb, 0xe3); return; case 5: insm(v, 0xd9, 6); return; case 6: insm(v, 0xdd, 6); return;
		case 7: v->code[v->len++] = 0x9b; v->nins++; v->op = 0x9b; return;
		default: ins(v, 0xd9, 0xe0); return;
		}
	case 14:
		for (k = 2 + rk(6); k--;) {
			static const uint8_t t[] = { 0xe0, 0xe1, 0xe8, 0xeb, 0xee, 0xf6, 0xf7, 0xfa, 0xfc, 0xe4, 0xe5, 0xf4 };
			v->img[0] |= 0x3f;
			switch (rk(6)) {
			case 0: ins(v, 0xd9, t[rk(12)]); break;
			case 1: ins(v, 0xd9, 0xc0 + rk(16)); break;
			case 2: ins(v, 0xdd, 0xd8 + rk(8)); break;
			case 3: ins(v, 0xde, 0xc1 | ar[rk(6)] << 3); break;
			default: ins(v, rk(2) ? 0xd8 : 0xdc, 0xc0 | ar[rk(6)] << 3 | rk(8)); break;
			}
		}
		return;
	default: {			/* transcendental functions of very small numbers, denormals among them */
		static const uint8_t t[] = { 0xf0, 0xf1, 0xf2, 0xf3, 0xf9, 0xfb, 0xfe, 0xff };
		setr(v, 0, rk(4) ? mk(rk(2), 1 + rk(0x3f00), rmant()) : mk(rk(2), 0, rn64() >> rk(63) | 1));
		setr(v, 1, rk(2) ? r80() : mk(rk(2), 0x3fff, 1ull << 63));
		ins(v, 0xd9, t[rk(8)]); return; }
	}
}
#define MEMLEN(g) ((g) == 12 || (g) == 13 ? 128 : 16)	/* as much of mem as is in the file; the rest is 5Ah */
/* file: header (magic, vectors in each group, seed, groups), then for each vector: Vec from len on with the code (76 bytes less the unused), img, mem, answer.
 * an answer as the words that differ from the start: 15 bytes of mask, then the words */
static void start_words(const Vec *v, uint16_t *w) { memcpy(w, v->img, 108); memcpy(w + 54, v->mem, 128); w[118] = 0; w[119] = 0; }
