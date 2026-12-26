/* fpu387_math.inc: the arithmetic of the 80387 in integers (no host floating point anywhere). Included by fpu387.inc.
 *
 * Num is a number on its way: sign, exponent (biased as in the 80-bit format, but any size) and a 128-bit significand whose
 * top bit is set, m = the 64 bits of the format, lo = what lies below them; the last bit of lo also stands for everything
 * lost further down ("sticky"). round80() turns it into the register format under the control word. The transcendental
 * functions use all 128 bits, so that one rounding at the end is nearly always the right one. */

typedef struct { u64 m; u32 se; } X80;				/* as in a register: se = sign and exponent */
typedef struct { u64 m, lo; s32 e; u8 s, k, dn; } Num;
typedef struct { u64 m, lo; s32 e; } Hp;			/* a constant */
enum { K_ZERO, K_NUM, K_INF, K_QNAN, K_SNAN, K_BAD };		/* K_BAD: formats the 387 does not support (unnormals, pseudo-NaNs ...) */
enum { FX_I = 1, FX_D = 2, FX_Z = 4, FX_O = 8, FX_U = 16, FX_P = 32, FX_SF = 64, FX_C1 = 0x200 };	/* bits of the status word */
enum { FC_0 = 0x100, FC_1 = 0x200, FC_2 = 0x400, FC_3 = 0x4000 };
#define TOPBIT 0x8000000000000000ull
#define BIAS   16383
#include "fpu387_tab.inc"

static FP u32 clz64(u64 v) { u32 h = v >> 32; return h ? __builtin_clz(h) : 32 + __builtin_clz((u32)v); }
static FP u64 mul64(u64 a, u64 b, u64 *lo)
{
	u32 a1 = a >> 32, a0 = a, b1 = b >> 32, b0 = b;
	u64 p = (u64)a0 * b0, q = (u64)a1 * b0 + (p >> 32), r = (u64)a0 * b1 + (u32)q;
	*lo = r << 32 | (u32)p;
	return (u64)a1 * b1 + (q >> 32) + (r >> 32);
}
/* (h:l) / d for d with its top bit set and h < d, in two steps of 32 bits; *rem = the remainder */
static FP u64 div64(u64 h, u64 l, u64 d, u64 *rem)
{
	u32 d1 = d >> 32, d0 = d, q[2];
	for (int i = 0; i < 2; i++) {
		u32 next = i ? (u32)l : (u32)(l >> 32);
		u64 qq, r, p;
		if ((h >> 32) >= d1) { qq = 0xffffffffu; r = h - qq * d1; }
		else { qq = h / d1; r = h - qq * d1; }
		p = qq * d0;
		while (!(r >> 32) && p > (r << 32 | next)) { qq--; p -= d0; r += d1; }
		h = (h << 32 | next) - qq * d;		/* fits: modulo 2^64 */
		q[i] = qq;
	}
	*rem = h;
	return (u64)q[0] << 32 | q[1];
}
static FP void shr_sticky(u64 *m, u64 *lo, u32 n)
{
	u64 a = *m, b = *lo, lost;
	if (!n) return;
	if (n >= 128) { *lo = (a | b) != 0; *m = 0; return; }
	if (n >= 64) { lost = b | (n > 64 ? a << (128 - n) : 0); b = n > 64 ? a >> (n - 64) : a; a = 0; }
	else { lost = b << (64 - n); b = b >> n | a << (64 - n); a >>= n; }
	*m = a;
	*lo = b | (lost != 0);
}
static FP void norm(Num *r)			/* set the top bit; m = lo = 0 stays zero */
{
	if (!r->m) {
		if (!r->lo) { r->k = K_ZERO; return; }
		r->m = r->lo; r->lo = 0; r->e -= 64;
	}
	u32 n = clz64(r->m);
	if (n) { r->m = r->m << n | r->lo >> (64 - n); r->lo <<= n; r->e -= n; }
	r->k = K_NUM;
}

/* ---- in and out of the register format ---- */
static FP void unpack(Num *n, const X80 *x)
{
	u32 e = x->se & 0x7fff;
	n->s = x->se >> 15 & 1;
	n->m = x->m;
	n->lo = 0;
	n->e = e;
	n->dn = 0;
	if (e == 0) {
		if (!x->m) { n->k = K_ZERO; return; }
		n->e = 1;
		n->dn = 1;
		norm(n);
	} else if (!(x->m >> 63)) n->k = K_BAD;
	else if (e != 0x7fff) n->k = K_NUM;
	else n->k = !(x->m << 1) ? K_INF : x->m >> 62 & 1 ? K_QNAN : K_SNAN;
}
static FP void set80(X80 *x, u32 s, u32 e, u64 m) { x->se = s << 15 | e; x->m = m; }
#define INDEF(x) set80(x, 1, 0x7fff, 0xc000000000000000ull)

static FP bool round_up(u32 rc, u32 s, u64 lo, bool odd)
{
	if (!lo) return false;
	if (rc == 0) return lo > TOPBIT || (lo == TOPBIT && odd);
	return rc == 1 ? s : rc == 2 ? !s : false;
}
/* Round n to pb significant bits (24, 53, 64) and pack it, with overflow and underflow as the masks want them. Results that
 * are tiny are recognised after rounding. Adds to f->ex. */
static FP void round80(Fpu *f, const Num *n, u32 pb, X80 *x)
{
	u64 m = n->m, lo = n->lo, ulp = 1ull << (64 - pb), was;
	s32 e = n->e;
	u32 rc = f->cw >> 10 & 3, ex = 0;
	bool tiny = e <= 0, sub = false;
	if (n->k == K_ZERO) { set80(x, n->s, 0, 0); return; }
	if (tiny) {
		if (e == 0) {		/* would it round up to the smallest normal number if the exponent had no end? */
			u64 l = pb == 64 ? lo : m << pb | (lo != 0);
			if ((m | (ulp - 1)) == ~0ull && round_up(rc, n->s, l, true)) tiny = false;
		}
		if (tiny && !(f->cw & FX_U)) { 	/* the handler gets the number with its exponent moved */
			ex |= FX_U;
			e += 24576;
			if (e <= 0) { f->ex |= ex | FX_P; set80(x, n->s, 0, 0); return; }	/* still too small (FSCALE) */
		}
		else {
			shr_sticky(&m, &lo, 1 - e);
			e = 0;
			sub = true;
		}
	}
	if (pb < 64) { lo = m << pb | (lo != 0); m &= ~(ulp - 1); }
	if (lo) { ex |= FX_P; if (tiny) ex |= FX_U; }
	if (round_up(rc, n->s, lo, (m & ulp) != 0)) {
		ex |= FX_C1;
		was = m;
		m += ulp;
		if (m < was) { m = TOPBIT; e++; }
	}
	if (sub && m >> 63) e = 1;
	if (e >= 0x7fff) {
		ex |= FX_O;
		if (!(f->cw & FX_O) && e - 24576 < 0x7fff) e -= 24576;
		else {
			ex |= FX_P;
			if (rc == 0 || (rc == 1 && n->s) || (rc == 2 && !n->s) || !(f->cw & FX_O)) { e = 0x7fff; m = TOPBIT; ex |= FX_C1; }
			else { e = 0x7ffe; m = ~(ulp - 1); ex &= ~FX_C1; }
		}
	}
	f->ex |= ex;
	set80(x, n->s, e, m);
}
static FP u32 pc_bits(Fpu *f) { u32 p = f->cw >> 8 & 3; return p == 0 ? 24 : p == 2 ? 53 : 64; }

/* ---- NaNs ---- */
static FP void nan2(const X80 *a, const Num *na, const X80 *b, const Num *nb, X80 *r)	/* at least one is a NaN */
{
	bool ha = na->k == K_QNAN || na->k == K_SNAN, hb = nb->k == K_QNAN || nb->k == K_SNAN;
	const X80 *p;
	if (!hb) p = a;
	else if (!ha) p = b;
	else if (na->k != nb->k) p = na->k == K_QNAN ? a : b;		/* a quiet and a signalling one: the quiet one */
	else {
		u64 ma = a->m, mb = b->m;
		p = ma > mb ? a : mb > ma ? b : (a->se >> 15) ? b : a;	/* the larger significand; equal: the positive one */
	}
	set80(r, p->se >> 15 & 1, 0x7fff, p->m | 0xc000000000000000ull);
}
/* The checks at the start of every operation on one or two numbers, in the 387's order: unsupported formats and signalling
 * NaNs, quiet NaNs, (the caller's own invalid cases,) denormals. True: r is the result already. b may be NULL. */
static FP bool nans(Fpu *f, const X80 *a, const Num *na, const X80 *b, const Num *nb, X80 *r)
{
	if (na->k < K_QNAN && (!b || nb->k < K_QNAN)) return false;
	if (na->k == K_BAD || (b && nb->k == K_BAD)) { f->ex |= FX_I; INDEF(r); return true; }
	if (na->k == K_SNAN || (b && nb->k == K_SNAN)) f->ex |= FX_I;
	nan2(a, na, b ? b : a, b ? nb : na, r);
	return true;
}
static FP bool invalid(Fpu *f, X80 *r) { f->ex |= FX_I; INDEF(r); return true; }
/* denormal operand: true if the handler wants it, that is, if nothing more is to be done */
static FP bool denorm_op(Fpu *f, const Num *a, const Num *b)
{
	if (!(a->dn | (b ? b->dn : 0))) return false;
	f->ex |= FX_D;
	return !(f->cw & FX_D);
}

/* ---- sum, product, quotient of Nums; r may be a or b ---- */
static FP void num_add(Num *r, const Num *a, const Num *b)	/* K_ZERO or K_NUM; the sign of an exact 0 is a's */
{
	Num x, y;
	if (b->k == K_ZERO) { *r = *a; return; }
	if (a->k == K_ZERO) { *r = *b; return; }
	if (a->e > b->e || (a->e == b->e && (a->m > b->m || (a->m == b->m && a->lo >= b->lo)))) { x = *a; y = *b; } else { x = *b; y = *a; }
	shr_sticky(&y.m, &y.lo, x.e - y.e);
	if (x.s == y.s) {
		u64 lo = x.lo + y.lo, c = lo < x.lo, m = x.m + y.m, c2 = m < x.m;
		m += c;
		c2 |= m < c;
		if (c2) { lo = lo >> 1 | m << 63 | (lo & 1); m = m >> 1 | TOPBIT; x.e++; }
		x.m = m; x.lo = lo;
	} else {
		u64 lo = x.lo - y.lo;
		x.m = x.m - y.m - (x.lo < y.lo);
		x.lo = lo;
		norm(&x);
	}
	*r = x;
}
static FP void num_mul(Num *r, const Num *a, const Num *b)	/* 64 x 64 bits exactly, 128 x 128 to the last few of 128 */
{
	u64 l, h = mul64(a->m, b->m, &l), t, u;
	if (a->k == K_ZERO || b->k == K_ZERO) { r->s = a->s ^ b->s; r->k = K_ZERO; r->m = r->lo = 0; return; }
	if (b->lo) { t = mul64(a->m, b->lo, &u); l += t; h += l < t; }
	if (a->lo) { t = mul64(a->lo, b->m, &u); l += t; h += l < t; }
	r->e = a->e + b->e - (BIAS - 1);
	r->s = a->s ^ b->s;
	r->k = K_NUM;
	if (!(h >> 63)) { h = h << 1 | l >> 63; l <<= 1; r->e--; }
	r->m = h; r->lo = l;
}
static FP void num_div(Num *r, const Num *a, const Num *b)	/* by the upper 64 bits of b; lo: half or not, and sticky */
{
	u64 h = a->m, l = 0, rem, q, d = b->m;
	s32 e = a->e - b->e + BIAS;
	if (h >= d) { l = h << 63; h >>= 1; } else e--;
	q = div64(h, l, d, &rem);
	r->lo = !rem ? 0 : rem > d - rem ? TOPBIT | 1 : rem == d - rem ? TOPBIT : 1;
	r->m = q;
	r->e = e;
	r->s = a->s ^ b->s;
	r->k = K_NUM;
}
static FP void hp_div(Num *r, const Num *a, const Num *b)	/* to about 126 bits: one step of correction after a 64-bit quotient */
{
	Num q, t, x = *a, y = *b;
	if (x.k == K_ZERO) { *r = x; r->s ^= y.s; return; }
	num_div(&q, &x, &y);
	q.lo = 0;
	num_mul(&t, &q, &y);
	t.s ^= 1;
	num_add(&t, &x, &t);
	if (t.k == K_ZERO) { *r = q; return; }
	num_div(&t, &t, &y);
	t.lo = 0;
	num_add(r, &q, &t);
}
static FP void hp_get(Num *r, const Hp *h) { r->m = h->m; r->lo = h->lo; r->e = h->e; r->s = r->dn = 0; r->k = h->m ? K_NUM : K_ZERO; }
static FP void num_int(Num *r, s32 v)
{
	r->s = v < 0;
	r->m = v < 0 ? -(u32)v : (u32)v;
	r->lo = 0;
	r->dn = 0;
	r->e = BIAS + 63;
	norm(r);
}

/* ---- the four operations; b's denormal mark is in nb (an m32 / m64 operand is no longer denormal in X80 form) ---- */
enum { A_ADD, A_MUL, A_COM, A_COMP, A_SUB, A_SUBR, A_DIV, A_DIVR };	/* the /r field of D8 */
/* false: an unmasked exception, r is not to be stored */
static FP bool arith(Fpu *f, u32 op, const X80 *a, const X80 *b, bool bdn, X80 *r)
{
	Num x, y, z;
	unpack(&x, a);
	unpack(&y, b);
	y.dn |= bdn;
	if (nans(f, a, &x, b, &y, r)) return !(f->ex & ~f->cw & FX_I);
	if (op == A_SUBR || op == A_DIVR) { z = x; x = y; y = z; op--; }
	z.s = x.s ^ y.s;
	switch (op) {
	case A_SUB: y.s ^= 1; /* fall through */
	case A_ADD:
		if (x.k == K_INF || y.k == K_INF) {
			if (x.k == y.k && x.s != y.s) goto inv;
			if (denorm_op(f, &x, &y)) return false;
			set80(r, x.k == K_INF ? x.s : y.s, 0x7fff, TOPBIT);
			return true;
		}
		if (denorm_op(f, &x, &y)) return false;
		if (x.k == K_ZERO && y.k == K_ZERO) { z = x; if (x.s != y.s) z.s = (f->cw >> 10 & 3) == 1; }
		else {
			num_add(&z, &x, &y);
			if (z.k == K_ZERO) z.s = (f->cw >> 10 & 3) == 1;
		}
		break;
	case A_MUL:
		if (x.k == K_INF || y.k == K_INF) {
			if (x.k == K_ZERO || y.k == K_ZERO) goto inv;
			if (denorm_op(f, &x, &y)) return false;
			set80(r, z.s, 0x7fff, TOPBIT);
			return true;
		}
		if (denorm_op(f, &x, &y)) return false;
		num_mul(&z, &x, &y);
		break;
	default:
		if (x.k == y.k && x.k != K_NUM) goto inv;		/* 0/0, inf/inf */
		if (y.k == K_ZERO && x.k != K_INF) {
			f->ex |= FX_Z;
			set80(r, z.s, 0x7fff, TOPBIT);
			return (f->cw & FX_Z) != 0;
		}
		if (denorm_op(f, &x, &y)) return false;
		if (x.k == K_INF) { set80(r, z.s, 0x7fff, TOPBIT); return true; }
		if (x.k == K_ZERO || y.k == K_INF) { set80(r, z.s, 0, 0); return true; }
		num_div(&z, &x, &y);
	}
	round80(f, &z, pc_bits(f), r);
	return true;
inv:
	invalid(f, r);
	return (f->cw & FX_I) != 0;
}
#define OK_ (!(f->ex & ~f->cw & (FX_I | FX_D | FX_Z)))

static FP bool f_sqrt(Fpu *f, const X80 *a, X80 *r)
{
	Num x;
	unpack(&x, a);
	if (nans(f, a, &x, NULL, NULL, r)) return OK_;
	if (x.k == K_ZERO) { *r = *a; return true; }
	if (x.s) { invalid(f, r); return OK_; }
	if (x.k == K_INF) { *r = *a; return true; }
	if (denorm_op(f, &x, NULL)) return false;
	/* the 64-bit root of the 128-bit m << 64 or m << 63, a bit at a time; the remainder needs 67 bits */
	s32 e = x.e - BIAS;
	u64 h = x.m, l = 0, rem = 0, s = 0;
	u32 rh = 0;
	if (!(e & 1)) { l = h << 63; h >>= 1; }
	for (int i = 0; i < 64; i++) {
		u64 t = s << 2 | 1;
		u32 th = s >> 62;
		rh = rh << 2 | (u32)(rem >> 62);
		rem = rem << 2 | h >> 62;
		h = h << 2 | l >> 62;
		l <<= 2;
		s <<= 1;
		if (rh > th || (rh == th && rem >= t)) { rh -= th + (rem < t); rem -= t; s |= 1; }
	}
	x.m = s;
	x.lo = !(rem | rh) ? 0 : rh || rem > s ? TOPBIT | 1 : 1;
	x.e = (e >> 1) + BIAS;
	x.k = K_NUM;
	round80(f, &x, pc_bits(f), r);
	return true;
}

/* ---- comparisons: the condition codes; quiet: only signalling NaNs are invalid ---- */
static FP u32 compare(Fpu *f, const X80 *a, const X80 *b, bool bdn, bool quiet)
{
	Num x, y;
	unpack(&x, a);
	unpack(&y, b);
	y.dn |= bdn;
	if (x.k >= K_QNAN || y.k >= K_QNAN) {
		if (!quiet || x.k > K_QNAN || y.k > K_QNAN) f->ex |= FX_I;
		return FC_0 | FC_2 | FC_3;
	}
	denorm_op(f, &x, &y);
	if (x.k == K_ZERO && y.k == K_ZERO) return FC_3;
	if (x.k == K_ZERO) return y.s ? 0 : FC_0;
	if (y.k == K_ZERO || x.s != y.s) return x.s ? FC_0 : 0;
	if (x.e == y.e && x.m == y.m) return FC_3;
	bool less = x.e != y.e ? x.e < y.e : x.m < y.m;
	return less != x.s ? FC_0 : 0;
}

/* ---- integers ---- */
static FP void from_int(X80 *r, u32 s, u64 v)
{
	if (!v) { set80(r, 0, 0, 0); return; }
	u32 n = clz64(v);
	set80(r, s, BIAS + 63 - n, v << n);
}
/* |x| rounded to a whole number under the control word; false: does not fit into 64 bits */
static FP bool to_whole(Fpu *f, const Num *x, u64 *v)
{
	u64 m = x->m, lo = 0;
	*v = 0;
	if (x->k == K_ZERO) return true;
	if (x->e >= BIAS + 64) return false;
	shr_sticky(&m, &lo, BIAS + 63 - x->e);
	if (lo) f->ex |= FX_P;
	if (round_up(f->cw >> 10 & 3, x->s, lo, m & 1)) { f->ex |= FX_C1; if (!++m) return false; }
	*v = m;
	return true;
}
static FP void int_invalid(Fpu *f) { f->ex = (f->ex & ~(FX_P | FX_C1)) | FX_I; }
static FP u64 to_int(Fpu *f, const X80 *a, u32 bits)		/* two's complement; indefinite = 80..0 */
{
	Num x;
	u64 v, top = 1ull << (bits - 1);
	unpack(&x, a);
	if (x.k >= K_INF || !to_whole(f, &x, &v) || v > (x.s ? top : top - 1)) { int_invalid(f); return top; }
	return x.s ? -v : v;
}
static FP void from_bcd(X80 *r, const u8 *b)
{
	u64 v = 0;
	for (int i = 8; i >= 0; i--) v = v * 100 + (b[i] >> 4) * 10 + (b[i] & 15);
	from_int(r, b[9] >> 7, v);
	if (!v) r->se = (u32)(b[9] >> 7) << 15;
}
static FP void to_bcd(Fpu *f, const X80 *a, u8 *b)
{
	Num x;
	u64 v;
	unpack(&x, a);
	if (x.k >= K_INF || !to_whole(f, &x, &v) || v > 999999999999999999ull) {
		int_invalid(f);
		memset(b, 0, 7);
		b[7] = 0xc0; b[8] = b[9] = 0xff;
		return;
	}
	u32 lo = v % 1000000000u, hi = v / 1000000000u;		/* nine digits each */
	for (int i = 0; i < 4; i++) { u32 d = lo % 100; lo /= 100; b[i] = d / 10 << 4 | d % 10; }
	b[4] = lo | (hi % 10) << 4;
	hi /= 10;
	for (int i = 5; i < 9; i++) { u32 d = hi % 100; hi /= 100; b[i] = d / 10 << 4 | d % 10; }
	b[9] = x.s << 7;
}
static FP bool f_rndint(Fpu *f, const X80 *a, X80 *r)
{
	Num x;
	u64 v;
	unpack(&x, a);
	*r = *a;
	if (nans(f, a, &x, NULL, NULL, r)) return OK_;
	if (x.k != K_NUM) return true;
	if (denorm_op(f, &x, NULL)) return false;
	if (x.e >= BIAS + 63) return true;
	to_whole(f, &x, &v);
	from_int(r, x.s, v);
	if (!v) r->se = (u32)x.s << 15;
	return true;
}

/* ---- the formats of memory ---- */
static FP void from_real(X80 *r, u64 v, bool dbl, bool *dn)	/* exact; a signalling NaN stays one */
{
	u32 s, e, fb = dbl ? 52 : 23, eb = dbl ? 11 : 8;
	u64 m;
	s = v >> (fb + eb) & 1;
	e = v >> fb & ((1u << eb) - 1);
	m = v << (64 - fb) >> 1;
	*dn = false;
	if (e == (1u << eb) - 1) set80(r, s, 0x7fff, m | TOPBIT);
	else if (e) set80(r, s, e + BIAS - ((1u << (eb - 1)) - 1), m | TOPBIT);
	else if (!m) set80(r, s, 0, 0);
	else {
		u32 n = clz64(m);
		*dn = true;
		set80(r, s, BIAS + 1 - ((1u << (eb - 1)) - 1) - n, m << n);
	}
}
static FP u64 to_real(Fpu *f, const X80 *a, bool dbl)		/* check f->ex against the masks before storing it */
{
	u32 fb = dbl ? 52 : 23, eb = dbl ? 11 : 8, emax = (1u << eb) - 1, rc = f->cw >> 10 & 3;
	u64 sg, m, lo, ulp;
	Num x;
	s32 e;
	unpack(&x, a);
	sg = (u64)x.s << (fb + eb);
	switch (x.k) {
	case K_ZERO: return sg;
	case K_INF: return sg | (u64)emax << fb;
	case K_BAD: f->ex |= FX_I; return (u64)(emax * 2 + 1) << (fb - 1) | 1ull << (fb + eb);
	case K_SNAN: f->ex |= FX_I; /* fall through */
	case K_QNAN: return sg | (u64)emax << fb | 1ull << (fb - 1) | (x.m << 1 >> (64 - fb));
	}
	e = x.e - BIAS + (s32)(emax >> 1);
	m = x.m;
	lo = 0;
	ulp = 1ull << (63 - fb);
	bool tiny = e <= 0;
	if (tiny) {
		if (e == 0 && (m | (ulp - 1)) == ~0ull && round_up(rc, x.s, m << (fb + 1), true)) tiny = false;
		if (tiny && !(f->cw & FX_U)) { f->ex |= FX_U; return 0; }
		shr_sticky(&m, &lo, 1 - e);
		e = 0;
	}
	lo = m << (fb + 1) | (lo != 0);
	m = m >> (63 - fb);
	if (lo) f->ex |= tiny ? FX_P | FX_U : FX_P;
	if (round_up(rc, x.s, lo, m & 1)) { f->ex |= FX_C1; m++; }
	if (e == 0) return sg | m;		/* a carry into the first normal number comes out right by itself */
	if (m >> (fb + 1)) { m >>= 1; e++; }
	if (e >= (s32)emax) {
		f->ex |= FX_O;
		if (!(f->cw & FX_O)) { f->ex &= ~(FX_P | FX_C1); return 0; }	/* nothing is stored, so nothing is lost */
		f->ex |= FX_P;
		if (rc == 0 || (rc == 1 && x.s) || (rc == 2 && !x.s)) { f->ex |= FX_C1; return sg | (u64)emax << fb; }
		f->ex &= ~FX_C1;
		return sg | (((u64)emax << fb) - 1);
	}
	return sg | (u64)e << fb | (m & ((1ull << fb) - 1));
}

/* ---- remainder, scale, extract ---- */
/* a pseudo-denormal that is handed on unchanged gets its proper exponent */
static FP void pseudo(X80 *x) { if (x->m >> 63 && !(x->se & 0x7fff)) x->se |= 1; }
/* a REM b. *cc = C0 C3 C1 (quotient bits 2, 1, 0) or C2 = not finished: the exponent has only been brought down some way.
 * *cc = CC_KEEP: no quotient (NaN, invalid): C0 and C3 stay */
#define CC_KEEP 0x10000
static FP bool f_prem(Fpu *f, const X80 *a, const X80 *b, bool ieee, X80 *r, u32 *cc)
{
	Num x, y;
	*cc = CC_KEEP;
	unpack(&x, a);
	unpack(&y, b);
	if (nans(f, a, &x, b, &y, r)) return OK_;
	if (x.k == K_INF || y.k == K_ZERO) { invalid(f, r); return OK_; }
	if (denorm_op(f, &x, &y)) return false;
	*cc = 0;
	*r = *a;
	if (x.k == K_ZERO) return true;
	if (y.k == K_INF) { pseudo(r); return true; }
	s32 d = x.e - y.e;
	u64 rem = x.m, q = 0;
	if (d < (ieee ? -1 : 0)) { round80(f, &x, 64, r); return true; }
	u32 n = d;
	bool part = false;
	if (d >= 64) { n = (d & 31) | 32; part = true; }
	if (d >= 0) {
		u32 over = 0;
		for (u32 i = 0;; i++) {
			q <<= 1;
			if (over || rem >= y.m) { rem -= y.m; q |= 1; }
			if (i == n) break;
			over = rem >> 63;
			rem <<= 1;
		}
		x.e = part ? x.e - (s32)n : y.e;
	}
	if (part) *cc = FC_2;
	else if (ieee) {		/* nearest, a tie to the even quotient */
		bool up;
		if (d < 0) up = rem > y.m;			/* a in units one place lower: a > b / 2 */
		else up = rem > y.m - rem || (rem == y.m - rem && (q & 1));
		if (up) {
			if (d < 0) {	/* 2b - a in a's units */
				u64 t = y.m - (rem - y.m);
				rem = t;
			} else rem = y.m - rem;
			x.s ^= 1;
			q++;
		}
	}
	if (!part) *cc = (q & 4 ? FC_0 : 0) | (q & 2 ? FC_3 : 0) | (q & 1 ? FC_1 : 0);
	x.m = rem;
	x.lo = 0;
	if (!rem) { set80(r, (a->se >> 15) & 1, 0, 0); return true; }
	norm(&x);
	round80(f, &x, 64, r);
	return true;
}
static FP bool f_scale(Fpu *f, const X80 *a, const X80 *b, X80 *r)
{
	Num x, y;
	unpack(&x, a);
	unpack(&y, b);
	if (nans(f, a, &x, b, &y, r)) return OK_;
	if (y.k == K_INF && (y.s ? x.k == K_INF : x.k == K_ZERO)) { invalid(f, r); return OK_; }
	if (denorm_op(f, &x, &y)) return false;
	*r = *a;
	if (x.k != K_NUM || y.k == K_ZERO) { pseudo(r); return true; }
	if (y.k == K_INF) { if (y.s) set80(r, x.s, 0, 0); else set80(r, x.s, 0x7fff, TOPBIT); return true; }
	s32 n = 0;
	if (y.k == K_NUM && y.e >= BIAS) {
		n = y.e > BIAS + 16 ? 0x10000 : (s32)(y.m >> (BIAS + 63 - y.e));
		if (y.s) n = -n;
	}
	x.e += n;
	round80(f, &x, 64, r);
	return true;
}

/* ---- transcendental functions ---- */
/* sum of c[0] + z c[step] + z^2 c[2 step] ..., n terms */
static FP void poly(Num *r, const Num *z, const Hp *c, int step, int n)
{
	Num t;
	hp_get(r, &c[(n - 1) * step]);
	for (int i = n - 2; i >= 0; i--) {
		num_mul(r, r, z);
		hp_get(&t, &c[i * step]);
		num_add(r, r, &t);
	}
}
/* x (finite, |x| < 2^63) = q pi/2 + r with |r| <= pi/4, for |x|; pi is the 387's: 66 bits */
#define PI2_M  0xc90fdaa22168c234ull
#define PI2_L  0xc000000000000000ull
static FP u32 trig_reduce(const Num *x, Num *r)
{
	u32 q = 0, over = 0;
	s32 e = x->e - BIAS;
	u64 h = x->m, l = 0;
	*r = *x;
	r->s = 0;
	if (e < -1) return 0;
	if (e < 0) { l = h << 63; h >>= 1; }
	else for (;; e--) {
		q <<= 1;
		if (over || h > PI2_M || (h == PI2_M && l >= PI2_L)) { h = h - PI2_M - (l < PI2_L); l -= PI2_L; q |= 1; }
		if (!e) break;
		over = h >> 63;
		h = h << 1 | l >> 63;
		l <<= 1;
	}
	if (h > PI2_M >> 1 || (h == PI2_M >> 1 && l > (PI2_L >> 1 | PI2_M << 63))) {	/* nearer to the next multiple */
		u64 t = PI2_L - l;
		h = PI2_M - h - (PI2_L < l);
		l = t;
		r->s = 1;
		q++;
	}
	r->m = h; r->lo = l;
	r->e = BIAS;
	norm(r);
	return q;
}
static FP void sin_cos(const Num *r, bool cosine, Num *v)	/* |r| <= pi/4 */
{
	Num z, one;
	num_mul(&z, r, r);
	z.s = 1;
	if (cosine) {		/* 1 - z/2 + ... = 1 + z (1/2! + z (1/4! ...)) with z = -r^2 */
		poly(v, &z, &t_fact[1], 2, 14);
		num_mul(v, v, &z);
		num_int(&one, 1);
		num_add(v, &one, v);
	} else {
		poly(v, &z, &t_fact[0], 2, 14);
		num_mul(v, v, r);
	}
}
#ifndef TRIG_TINY
#define TRIG_TINY 68
#endif
enum { T_SIN = 1, T_COS = 2, T_TAN = 4 };
/* What: T_SIN, T_COS (both: r1 = sine, r2 = cosine), T_TAN. false: x is too large, C2 */
static FP bool f_trig(Fpu *f, const X80 *a, u32 what, X80 *r1, X80 *r2, bool *big)
{
	Num x, r, s = { 0 }, c = { 0 };
	*big = false;
	unpack(&x, a);
	if (nans(f, a, &x, NULL, NULL, r1)) { *r2 = *r1; return OK_; }
	if (x.k == K_INF) { invalid(f, r1); *r2 = *r1; return OK_; }
	if (x.k == K_ZERO) {
		if (what != T_COS) *r1 = *a; else set80(r1, 0, BIAS, TOPBIT);
		set80(r2, 0, BIAS, TOPBIT);
		return true;
	}
	if (x.e >= BIAS + 63) { *big = true; return true; }
	if (denorm_op(f, &x, NULL)) return false;
	if (x.e < BIAS - TRIG_TINY) {		/* x (or 1) in every rounding mode, as Intel's do */
		if (what == T_COS) set80(r1, 0, BIAS, TOPBIT);
		else {
			round80(f, &x, 64, r1);
			if (x.e <= 0) f->ex |= FX_U;
		}
		set80(r2, 0, BIAS, TOPBIT);
		f->ex |= FX_P;
		return true;
	}
	u32 q = trig_reduce(&x, &r);
	if (what != T_COS) {			/* sine, or the numerator of the tangent */
		sin_cos(&r, q & 1, &s);
		s.s ^= x.s ^ (q >> 1 & 1);
	}
	if (what != T_SIN) {
		sin_cos(&r, !(q & 1), &c);
		c.s ^= (q ^ q >> 1) & 1;
	}
	/* none of these is ever exact: say so where the difference is below 128 bits */
	c.lo |= 1;
	if (what == T_TAN) { hp_div(&s, &s, &c); s.lo |= 1; round80(f, &s, 64, r1); return true; }
	s.lo |= 1;
	if (what & T_COS) round80(f, &c, 64, what == T_COS ? r1 : r2);
	if (what & T_SIN) round80(f, &s, 64, r1);
	return true;
}
/* atan(b / a), quadrant by both signs */
static FP bool f_patan(Fpu *f, const X80 *a, const X80 *b, X80 *r)
{
	Num x, y, u, v, t, z;
	unpack(&x, a);
	unpack(&y, b);
	if (nans(f, a, &x, b, &y, r)) return OK_;
	if (denorm_op(f, &x, &y)) return false;
	u32 sx = x.s, sy = y.s;
	x.s = y.s = 0;
	if (y.k == K_ZERO || (x.k == K_INF && y.k != K_INF)) {	/* 0 or pi */
		if (!sx) { set80(r, sy, 0, 0); return true; }
		hp_get(&v, &t_con[1]);
	} else if (x.k == K_ZERO || (y.k == K_INF && x.k != K_INF)) hp_get(&v, &t_con[0]);
	else if (x.k == K_INF) {			/* both: pi/4 or 3 pi/4 */
		hp_get(&v, &t_con[0]);
		v.e--;
		if (sx) { num_int(&t, 3); num_mul(&v, &v, &t); }
	} else {
		bool swap = y.e > x.e || (y.e == x.e && y.m > x.m);
		if (swap) { t = x; x = y; y = t; }
		s32 d = x.e - y.e;
		u32 k = 0;				/* the quotient in sixteenths */
		if (d < 6) k = (u32)((((y.m >> 32) << 5 >> d) / (x.m >> 32) + 1) >> 1);
		if (!k) hp_div(&u, &y, &x);
		else {					/* atan(y/x) = atan(k/16) + atan((y - x k/16) / (x + y k/16)) */
			num_int(&t, k);
			t.e -= 4;
			num_mul(&u, &x, &t);
			u.s = 1;
			num_add(&u, &y, &u);
			num_mul(&v, &y, &t);
			num_add(&v, &x, &v);
			hp_div(&u, &u, &v);
		}
		num_mul(&z, &u, &u);
		z.s = 1;
		{	/* u - u^3/3 + u^5/5 ...: the signs of t_odd's terms come from z */
			poly(&v, &z, t_odd, 1, 13);
			num_mul(&v, &v, &u);
		}
		if (k) { hp_get(&t, &t_atan[k]); num_add(&v, &t, &v); }
		if (swap) { hp_get(&t, &t_con[0]); v.s ^= 1; num_add(&v, &t, &v); }
		if (sx) { hp_get(&t, &t_con[1]); v.s ^= 1; num_add(&v, &t, &v); }
	}
	v.s = sy;
	v.lo |= 1;				/* never exact, even where 128 bits do not show it */
	round80(f, &v, 64, r);
	return true;
}
/* log2(v), v > 0; vm1 = v - 1 */
static FP void log2_num(const Num *v, const Num *vm1, Num *r)
{
	Num g = *v, c, n, d, z, t;
	s32 e = v->e - BIAS;
	g.e = BIAS;					/* 1 <= g < 2 */
	u32 k = (u32)(g.m >> 58);			/* thirty-seconds: 32 to 63 */
	k = (k + 1) >> 1;				/* sixteenths, rounded: 16 to 32 */
	if (k >= 23) e++;
	if (e == 0 && (k == 16 || k == 32)) { n = *vm1; g = *v; num_int(&c, 1); }
	else { num_int(&c, k); c.e -= 4; n = c; n.s = 1; num_add(&n, &g, &n); }
	num_add(&d, &g, &c);
	if (n.k == K_ZERO) *r = n;
	else {
		hp_div(&n, &n, &d);
		num_mul(&z, &n, &n);
		poly(r, &z, t_odd, 1, 12);
		num_mul(r, r, &n);
		hp_get(&t, &t_con[3]);
		num_mul(r, r, &t);
	}
	bool exact = n.k == K_ZERO && (k == 16 || k == 32);	/* a power of two */
	hp_get(&t, &t_log[k - 16]);
	t.s = k >= 23;
	num_add(r, r, &t);
	num_int(&t, e);
	num_add(r, r, &t);
	if (r->k == K_ZERO) r->s = 0;
	else if (!exact) r->lo |= 1;
}
static FP bool f_yl2x(Fpu *f, const X80 *a, const X80 *b, bool p1, X80 *r)	/* b log2(a), b log2(a + 1) */
{
	Num x, y, one, v, l;
	unpack(&x, a);
	unpack(&y, b);
	if (nans(f, a, &x, b, &y, r)) return OK_;
	num_int(&one, 1);
	if (p1) {
		if (x.k == K_INF) {
			if (x.s || y.k == K_ZERO) goto inv;
			if (denorm_op(f, &x, &y)) return false;
			set80(r, y.s, 0x7fff, TOPBIT);
			return true;
		}
		if (x.k == K_ZERO) {
			if (y.k == K_INF) goto inv;
			if (denorm_op(f, &x, &y)) return false;
			set80(r, x.s ^ y.s, 0, 0);
			return true;
		}
		if (x.s && x.e >= BIAS) goto inv;		/* -1 and below: outside of what the instruction is for */
		if (y.k == K_INF) { if (denorm_op(f, &x, &y)) return false; set80(r, x.s ^ y.s, 0x7fff, TOPBIT); return true; }
		if (denorm_op(f, &x, &y)) return false;
		if (y.k == K_ZERO) { set80(r, x.s ^ y.s, 0, 0); return true; }
		num_add(&v, &one, &x);
		log2_num(&v, &x, &l);
	} else {
		if (x.k == K_ZERO) {
			if (y.k == K_ZERO) goto inv;
			if (y.k == K_INF) { set80(r, !y.s, 0x7fff, TOPBIT); return true; }
			f->ex |= FX_Z;
			set80(r, !y.s, 0x7fff, TOPBIT);
			return OK_;
		}
		if (x.s) goto inv;
		if (x.k == K_INF) {
			if (y.k == K_ZERO) goto inv;
			if (denorm_op(f, &x, &y)) return false;
			set80(r, y.s, 0x7fff, TOPBIT);
			return true;
		}
		bool is1 = x.e == BIAS && x.m == TOPBIT, less = x.e < BIAS;
		if (y.k == K_INF) {
			if (is1) goto inv;
			if (denorm_op(f, &x, &y)) return false;
			set80(r, y.s ^ less, 0x7fff, TOPBIT);
			return true;
		}
		if (denorm_op(f, &x, &y)) return false;
		if (y.k == K_ZERO || is1) { set80(r, y.s ^ less, 0, 0); return true; }
		one.s = 1;
		num_add(&v, &x, &one);
		log2_num(&x, &v, &l);
	}
	bool never = l.lo & 1;
	num_mul(&l, &l, &y);
	if (never) l.lo |= 1;
	round80(f, &l, 64, r);
	return true;
inv:
	invalid(f, r);
	return OK_;
}
static FP bool f_2xm1(Fpu *f, const X80 *a, X80 *r)
{
	Num x, t, p, z;
	unpack(&x, a);
	if (nans(f, a, &x, NULL, NULL, r)) return OK_;
	*r = *a;
	if (x.k == K_ZERO) return true;
	if (x.k == K_INF) { if (x.s) set80(r, 1, BIAS, TOPBIT); return true; }
	if (denorm_op(f, &x, NULL)) return false;
	if (x.e >= BIAS) {			/* 1 and -1 are good, beyond them the instruction promises nothing: unchanged */
		if (x.e > BIAS || x.m != TOPBIT) f->ex |= FX_P;
		if (x.e == BIAS && x.m == TOPBIT && x.s) set80(r, 1, BIAS - 1, TOPBIT);
		return true;
	}
	s32 k = 0;
	if (x.e >= BIAS - 5) k = (s32)(((u32)(x.m >> 32) >> (BIAS + 26 - x.e)) + 1) >> 1;	/* |x| in sixteenths, rounded */
	if (x.s) k = -k;
	num_int(&t, -k);
	t.e -= 4;
	if (k) num_add(&x, &x, &t);
	if (x.k == K_ZERO) { p.k = K_ZERO; p.m = p.lo = 0; p.s = 0; }
	else {
		hp_get(&t, &t_con[2]);
		num_mul(&z, &x, &t);		/* e^z - 1 = z (1 + z/2! + z^2/3! ...) */
		poly(&p, &z, t_fact, 1, 16);
		num_mul(&p, &p, &z);
	}
	if (k) {				/* 2^(k/16) p + (2^(k/16) - 1) */
		hp_get(&t, &t_exp[k & 15]);
		t.e += k >> 4;
		num_mul(&p, &p, &t);
		num_int(&z, -1);
		num_add(&t, &t, &z);
		num_add(&p, &t, &p);
	}
	p.lo |= 1;
	round80(f, &p, 64, r);
	return true;
}
