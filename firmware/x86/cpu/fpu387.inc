/* fpu387.inc: the 80387, included by vnb386.c when VNB386_FPU is 1. The arithmetic is in fpu387_math.inc.
 *
 * It answers only after cpui386_enable_fpu(); before that D8-DF and WAIT do what they always did. All code and tables lie in
 * sections of their own (.text.fpu387, .rodata.fpu387), so that the firmware can leave them in flash.
 *
 * An instruction works on copies: memory is read first, results go to memory before a register changes, f->ex collects the
 * exceptions, and fin() at the end puts them into the status word. So a page fault anywhere leaves the FPU as it was.
 *
 * Errors (an exception that is not masked): as on an AT. The error raises IRQ 13 through the machine's function (vnb386_fpu_irq)
 * and holds the BUSY line: the next FPU instruction that waits, and WAIT, stand still until the handler writes port F0h
 * (vnb386_fpu_ready). Without such a function the line goes to the 386's ERROR pin: interrupt 16 at the next waiting one. */
#define FP	__attribute__((section(".text.fpu387")))
#define FP_TAB	__attribute__((section(".rodata.fpu387")))
typedef struct Fpu387 Fpu;
#include "fpu387_math.inc"

#define PHYS(i)	 ((f->top + (i)) & 7)
#define EMPTY(i) (!(f->used >> PHYS(i) & 1))
#define UNMASKED_PRE() (f->ex & ~f->cw & (FX_I | FX_D | FX_Z))

static FP void fpu_init(Fpu *f)
{
	f->cw = 0x37f;
	f->sw = 0;
	f->top = 0;
	f->used = 0;
	f->busy = 0;
	f->fcs = f->fds = f->fop = 0;
	f->fip = f->fdp = 0;
}
static FP u32 sw_get(Fpu *f) { return f->sw | (u32)f->top << 11; }
/* the summary bits follow the flags and the masks; a new error goes out */
static FP void summary(CPUI386 *cpu)
{
	Fpu *f = &cpu->fpu;
	u32 was = f->sw & 0x80;
	f->sw &= ~0x8080u;
	if (f->sw & ~f->cw & 0x3f) {
		f->sw |= 0x8080;
		if (!was && f->irq) {
			f->busy = 1;
			f->irq(f->irq_ctx);
			STOP_SLICE();			/* the interrupt can be taken from here on */
		}
	} else f->busy = 0;
}
/* the end of an instruction: its exceptions (and C1) into the status word; cc: the condition codes among `mask' */
static FP void fin(CPUI386 *cpu, u32 cc, u32 mask)
{
	Fpu *f = &cpu->fpu;
	f->sw = (f->sw & ~(mask | FC_1)) | (cc & mask) | f->ex;
	if (f->ex & 0x3f) summary(cpu);
}
static FP X80 get(Fpu *f, u32 i) { u32 p = PHYS(i); X80 x = { f->m[p], f->se[p] }; return x; }
static FP void put(Fpu *f, u32 i, const X80 *x) { u32 p = PHYS(i); f->m[p] = x->m; f->se[p] = x->se; f->used |= 1u << p; }
static FP void pop(Fpu *f) { f->used &= ~(1u << f->top); f->top = (f->top + 1) & 7; }
static FP void push(Fpu *f, const X80 *x) { f->top = (f->top - 1) & 7; put(f, 0, x); }
static FP bool lack(Fpu *f, u32 i) { if (EMPTY(i)) { f->ex = FX_I | FX_SF; return true; } return false; }	/* stack underflow */
static FP bool full(Fpu *f) { if (!EMPTY(7)) { f->ex = FX_I | FX_SF | FX_C1; return true; } return false; }		/* overflow */
/* load: push x, or the indefinite when there is no room */
static FP void load(CPUI386 *cpu, X80 *x)
{
	Fpu *f = &cpu->fpu;
	if (full(f)) INDEF(x);
	if (!UNMASKED_PRE()) push(f, x);
	fin(cpu, 0, 0);
}

/* ---- the environment ---- */
static FP u32 tags(Fpu *f)
{
	u32 t = 0;
	for (u32 i = 0; i < 8; i++) {
		u32 e = f->se[i] & 0x7fff, k;
		if (!(f->used >> i & 1)) k = 3;
		else if (e == 0) k = f->m[i] ? 2 : 1;
		else k = e == 0x7fff || !(f->m[i] >> 63) ? 2 : 0;
		t |= k << (2 * i);
	}
	return t;
}
static FP u32 env_put(CPUI386 *cpu, Seg *s, u32 a, bool o32)
{
	Fpu *f = &cpu->fpu;
	u32 w[7], ip = f->fip, dp = f->fdp;
	w[0] = f->cw; w[1] = sw_get(f); w[2] = tags(f);
	if (PM_()) {
		w[3] = ip; w[4] = f->fcs | (o32 ? (u32)f->fop << 16 : 0);
		w[5] = dp; w[6] = f->fds | 0xffff0000u;
	} else {
		ip += (u32)f->fcs << 4;
		dp += (u32)f->fds << 4;
		w[3] = ip | 0xffff0000u; w[4] = (o32 ? ip >> 16 << 12 : ip >> 4 & 0xf000) | f->fop;
		w[5] = dp | 0xffff0000u; w[6] = o32 ? dp >> 16 << 12 : dp >> 4 & 0xf000;
	}
	for (int i = 0; i < 7; i++) {
		if (o32) wr32(cpu, s, a + 4 * i, i < 3 ? w[i] | 0xffff0000u : w[i]);
		else wr16(cpu, s, a + 2 * i, w[i]);
	}
	return a + (o32 ? 28 : 14);
}
static FP u32 env_get(CPUI386 *cpu, Seg *s, u32 a, bool o32, u32 *w)
{
	for (int i = 0; i < 7; i++) w[i] = o32 ? rd32(cpu, s, a + 4 * i) : rd16(cpu, s, a + 2 * i);
	return a + (o32 ? 28 : 14);
}
static FP void env_set(CPUI386 *cpu, const u32 *w, bool o32)
{
	Fpu *f = &cpu->fpu;
	f->cw = (w[0] & 0x1f3f) | 0x40;
	f->sw = w[1] & 0x477f;
	f->top = w[1] >> 11 & 7;
	f->used = 0;
	for (int i = 0; i < 8; i++) if ((w[2] >> (2 * i) & 3) != 3) f->used |= 1u << i;	/* only empty or not counts */
	if (PM_()) {
		f->fip = w[3]; f->fcs = w[4]; f->fdp = w[5]; f->fds = w[6];
		if (o32) f->fop = w[4] >> 16 & 0x7ff;
	} else {
		f->fop = w[4] & 0x7ff;
		f->fcs = f->fds = 0;
		f->fip = (w[3] & 0xffff) | (o32 ? (w[4] & 0xffff000) << 4 : (w[4] & 0xf000) << 4);
		f->fdp = (w[5] & 0xffff) | (o32 ? (w[6] & 0xffff000) << 4 : (w[6] & 0xf000) << 4);
	}
	summary(cpu);
}

/* BUSY held by an error nobody has looked at yet: true = this instruction has to wait (it is run again) */
static FP bool must_wait(CPUI386 *cpu)
{
	Fpu *f = &cpu->fpu;
	if (f->busy) { STOP_SLICE(); return true; }
	if ((f->sw & 0x80) && !f->irq) raise_(cpu, X_MF, 0);
	return false;
}
static FP const u8 *fpu_wait(CPUI386 *cpu, const u8 *pc) { return must_wait(cpu) ? cpu->pc0 : pc; }

/* the operand of the D8 / DA / DC / DE groups with one from memory */
static FP void mem_operand(CPUI386 *cpu, u32 op, Seg *s, u32 a, X80 *x, bool *dn)
{
	u32 v = op == 6 ? (u32)(s16)rd16(cpu, s, a) : rd32(cpu, s, a);
	*dn = false;
	if (op == 0) from_real(x, v, false, dn);
	else if (op == 4) from_real(x, v | (u64)rd32(cpu, s, a + 4) << 32, true, dn);
	else from_int(x, v >> 31, (s32)v < 0 ? -v : v);
}
/* D8 / DC / DE / DA arithmetic: ST(d) = ST(d) op src */
static FP void do_arith(CPUI386 *cpu, u32 op, u32 d, const X80 *src, bool dn, bool swap, bool popit)
{
	Fpu *f = &cpu->fpu;
	X80 r;
	if (f->ex) INDEF(&r);			/* a register was empty */
	else {
		X80 a = get(f, d);
		if (swap) arith(f, op, src, &a, dn, &r); else arith(f, op, &a, src, dn, &r);
	}
	if (!UNMASKED_PRE()) { put(f, d, &r); if (popit) pop(f); }
	fin(cpu, 0, 0);
}
static FP void do_compare(CPUI386 *cpu, const X80 *b, bool dn, bool quiet, int pops)
{
	Fpu *f = &cpu->fpu;
	u32 cc = FC_0 | FC_2 | FC_3;
	if (!f->ex) { X80 a = get(f, 0); cc = compare(f, &a, b, dn, quiet); }
	if (!UNMASKED_PRE()) while (pops--) pop(f);
	fin(cpu, cc, FC_0 | FC_2 | FC_3);
}
/* FLD1 FLDL2T FLDL2E FLDPI FLDLG2 FLDLN2 FLDZ: 128 bits, rounded as the control word says */
static const Hp t_const[7] FP_TAB = {
	{ TOPBIT, 0, BIAS }, { 0xd49a784bcd1b8afeull, 0x492bf6ff4dafdb4cull, BIAS + 1 }, { 0xb8aa3b295c17f0bbull, 0xbe87fed0691d3e88ull, BIAS },
	{ 0xc90fdaa22168c234ull, 0xc4c6628b80dc1cd1ull, BIAS + 1 }, { 0x9a209a84fbcff798ull, 0x8f8959ac0b7c9178ull, BIAS - 2 },
	{ 0xb17217f7d1cf79abull, 0xc9e3b39803f2f6afull, BIAS - 1 }, { 0, 0, 0 } };

/* D9 E0-FF */
static FP void fpu_d9(CPUI386 *cpu, u32 n)
{
	Fpu *f = &cpu->fpu;
	X80 a = get(f, 0), b = get(f, 1), r, r2;
	u32 cc = 0;
	bool big;
	switch (n) {
	case 0xe0: case 0xe1:			/* FCHS FABS */
		if (lack(f, 0)) INDEF(&a); else a.se = n == 0xe0 ? a.se ^ 0x8000 : a.se & 0x7fff;
		if (!UNMASKED_PRE()) put(f, 0, &a);
		break;
	case 0xe4:				/* FTST */
		set80(&b, 0, 0, 0);
		lack(f, 0);
		do_compare(cpu, &b, false, false, 0);
		return;
	case 0xe5:				/* FXAM */
		cc = (a.se >> 15 & 1) << 9;
		if (EMPTY(0)) cc |= FC_3 | FC_0;
		else {
			static const u16 t_xam[6] FP_TAB = { FC_3, FC_2, FC_2 | FC_0, FC_0, FC_0, 0 };
			Num x;
			unpack(&x, &a);
			cc |= x.dn ? FC_3 | FC_2 : t_xam[x.k];
		}
		f->ex = cc & FC_1;
		fin(cpu, cc, FC_0 | FC_2 | FC_3);
		return;
	case 0xe8: case 0xe9: case 0xea: case 0xeb: case 0xec: case 0xed: case 0xee: {
		Num x;
		hp_get(&x, &t_const[n - 0xe8]);
		round80(f, &x, 64, &r);
		f->ex = 0;
		load(cpu, &r);
		return; }
	case 0xf6: f->top = (f->top - 1) & 7; break;	/* FDECSTP */
	case 0xf7: f->top = (f->top + 1) & 7; break;	/* FINCSTP */
	case 0xf0: case 0xfa: case 0xfc:		/* F2XM1 FSQRT FRNDINT */
		if (lack(f, 0)) INDEF(&r);
		else if (n == 0xf0) f_2xm1(f, &a, &r);
		else if (n == 0xfa) f_sqrt(f, &a, &r);
		else f_rndint(f, &a, &r);
		if (!UNMASKED_PRE()) put(f, 0, &r);
		break;
	case 0xf1: case 0xf3: case 0xf9:		/* FYL2X FPATAN FYL2XP1: into ST(1), pop */
		if (lack(f, 0) || lack(f, 1)) INDEF(&r);
		else if (n == 0xf3) f_patan(f, &a, &b, &r);
		else f_yl2x(f, &a, &b, n == 0xf9, &r);
		if (!UNMASKED_PRE()) { put(f, 1, &r); pop(f); }
		break;
	case 0xf5: case 0xf8: case 0xfd:		/* FPREM1 FPREM FSCALE */
		cc = CC_KEEP;
		if (lack(f, 0) || lack(f, 1)) INDEF(&r);
		else if (n == 0xfd) f_scale(f, &a, &b, &r);
		else f_prem(f, &a, &b, n == 0xf5, &r, &cc);
		if (!UNMASKED_PRE()) put(f, 0, &r);
		if (n == 0xfd) break;
		f->ex |= cc & FC_1;
		fin(cpu, cc, cc == CC_KEEP ? FC_2 : FC_0 | FC_2 | FC_3);
		return;
	case 0xf4: {					/* FXTRACT */
		Num x;
		if (lack(f, 0) || full(f)) { INDEF(&r); INDEF(&r2); }
		else {
			unpack(&x, &a);
			if (nans(f, &a, &x, NULL, NULL, &r)) r2 = r;
			else if (x.k == K_ZERO) { f->ex |= FX_Z; set80(&r, 1, 0x7fff, TOPBIT); r2 = a; }
			else if (x.k == K_INF) { set80(&r, 0, 0x7fff, TOPBIT); r2 = a; }
			else {
				s32 e = x.e - BIAS;
				denorm_op(f, &x, NULL);
				from_int(&r, e < 0, e < 0 ? -e : e);
				set80(&r2, x.s, BIAS, x.m);
			}
		}
		if (!UNMASKED_PRE()) { put(f, 0, &r); push(f, &r2); }
		break; }
	case 0xf2: case 0xfb: case 0xfe: case 0xff:	/* FPTAN FSINCOS FSIN FCOS */
		big = false;
		if (lack(f, 0) || ((n == 0xf2 || n == 0xfb) && full(f))) { INDEF(&r); r2 = r; }
		else f_trig(f, &a, n == 0xf2 ? T_TAN : n == 0xfb ? T_SIN | T_COS : n == 0xfe ? T_SIN : T_COS, &r, &r2, &big);
		if (!big && !UNMASKED_PRE()) {
			put(f, 0, &r);
			if (n == 0xf2 && !(f->ex & FX_I) && (r.se & 0x7fff) != 0x7fff) set80(&r2, 0, BIAS, TOPBIT);
			if (n == 0xf2 || n == 0xfb) push(f, &r2);
		}
		fin(cpu, big ? FC_2 : 0, FC_2);
		return;
	default: return;				/* D0 FNOP and what the 387 has no meaning for */
	}
	/* C1 of an inexact FYL2XP1: 1, "rounded up". Landmark 6.00 knows an Intel 387 from a Cyrix by it (log2 1.4: C1 = 1 on the Intel, whose result is rounded up
	 * there; the true value, ours and a Core i7's, is a quarter of a unit above the lower one). The result itself stays the right one */
	if (n == 0xf9 && (f->ex & (FX_P | FX_I)) == FX_P) f->ex |= FX_C1;
	fin(cpu, 0, 0);
}
static FP void do_xch(CPUI386 *cpu, u32 i)
{
	Fpu *f = &cpu->fpu;
	X80 a = get(f, 0), b = get(f, i);
	if (EMPTY(0)) { f->ex = FX_I | FX_SF; INDEF(&a); }
	if (EMPTY(i)) { f->ex = FX_I | FX_SF; INDEF(&b); }
	if (!UNMASKED_PRE()) { put(f, 0, &b); put(f, i, &a); }
	fin(cpu, 0, 0);
}

/* the forms without memory */
static FP void fpu_reg(CPUI386 *cpu, u32 op, u32 m)
{
	Fpu *f = &cpu->fpu;
	u32 i = m & 7, g = m >> 3 & 7;
	X80 x;
	switch (op) {
	case 0: case 4: case 6:			/* D8: ST0 op= STi; DC, DE: STi op= ST0, DE pops */
		if (op == 6 && g == A_COMP && i != 1) goto compare1;	/* DE D8+i, but D9, is only another FCOMP */
		if (g == A_COM || g == A_COMP) {
	compare1:	if (!lack(f, 0)) lack(f, i);
			x = get(f, i);
			do_compare(cpu, &x, false, false, op == 6 && g == A_COMP && i == 1 ? 2 : g == A_COMP || op == 6);
			return;
		}
		if (!lack(f, 0)) lack(f, i);
		if (op == 0) { x = get(f, i); do_arith(cpu, g, 0, &x, false, false, false); }
		else { x = get(f, 0); do_arith(cpu, g, i, &x, false, true, op == 6); }
		return;
	case 1:
		if (m >= 0xe0) { fpu_d9(cpu, m); return; }
		if (g == 0) { x = get(f, i); if (lack(f, i)) INDEF(&x); if (!(f->ex)) load(cpu, &x); else { if (!UNMASKED_PRE()) push(f, &x); fin(cpu, 0, 0); } return; }
		if (g == 1) { do_xch(cpu, i); return; }
		if (g == 3) goto store;			/* D9 D8+i: another FSTP */
		return;
	case 2:
		if (m == 0xe9) { if (!lack(f, 0)) lack(f, 1); x = get(f, 1); do_compare(cpu, &x, false, true, 2); }	/* FUCOMPP */
		return;
	case 5:
		if (g == 0) { f->used &= ~(1u << PHYS(i)); fin(cpu, 0, 0); return; }	/* FFREE */
		if (g == 1) { do_xch(cpu, i); return; }
		if (g == 2 || g == 3) {
	store:		x = get(f, 0);
			if (lack(f, 0)) INDEF(&x);
			if (!UNMASKED_PRE()) { put(f, i, &x); if (g != 2 || op == 7) pop(f); }
			fin(cpu, 0, 0);
			return;
		}
		if (g == 4 || g == 5) {			/* FUCOM FUCOMP */
			if (!lack(f, 0)) lack(f, i);
			x = get(f, i);
			do_compare(cpu, &x, false, true, g == 5);
		}
		return;
	case 7:
		if (g == 0) { f->used &= ~(1u << PHYS(i)); pop(f); fin(cpu, 0, 0); return; }	/* FFREEP */
		if (g == 1) { do_xch(cpu, i); return; }
		if (g == 2 || g == 3) goto store;
		return;
	}
}

/* the forms with memory, but control instructions */
static FP void fpu_mem(CPUI386 *cpu, u32 op, u32 g, Seg *s, u32 a)
{
	Fpu *f = &cpu->fpu;
	X80 x;
	bool dn;
	if (!(op & 1)) {				/* arithmetic and comparisons */
		mem_operand(cpu, op, s, a, &x, &dn);
		lack(f, 0);
		if (g == A_COM || g == A_COMP) do_compare(cpu, &x, dn, false, g == A_COMP);
		else do_arith(cpu, g, 0, &x, dn, false, false);
		return;
	}
	switch ((op & 6) << 2 | g) {
	case 0: case 16:				/* FLD m32, m64 */
		mem_operand(cpu, op - 1, s, a, &x, &dn);
		if (!full(f)) {
			if ((x.se & 0x7fff) == 0x7fff && x.m << 1 && !(x.m >> 62 & 1)) { f->ex |= FX_I; x.m |= 1ull << 62; }
			if (!UNMASKED_PRE()) push(f, &x);
			if (dn) f->ex |= FX_D;		/* the number is loaded whether that is masked or not */
			fin(cpu, 0, 0);
		} else load(cpu, &x);
		return;
	case 8: case 24:				/* FILD m32, m16 */
		mem_operand(cpu, op == 3 ? 2 : 6, s, a, &x, &dn);
		load(cpu, &x);
		return;
	case 24 + 5: {					/* FILD m64 */
		u64 v = rd32(cpu, s, a);
		v |= (u64)rd32(cpu, s, a + 4) << 32;
		from_int(&x, v >> 63, v >> 63 ? -v : v);
		load(cpu, &x);
		return; }
	case 8 + 5:					/* FLD m80 */
		x.m = rd32(cpu, s, a);
		x.m |= (u64)rd32(cpu, s, a + 4) << 32;
		x.se = rd16(cpu, s, a + 8);
		load(cpu, &x);
		return;
	case 24 + 4: {					/* FBLD */
		u8 b[12];
		for (int i = 0; i < 8; i += 4) ST32(b + i, rd32(cpu, s, a + i));
		ST16(b + 8, rd16(cpu, s, a + 8));
		from_bcd(&x, b);
		load(cpu, &x);
		return; }
	}
	/* stores */
	x = get(f, 0);
	bool none = lack(f, 0);
	if (none) INDEF(&x);
	switch ((op & 6) << 2 | g) {
	case 2: case 3: case 16 + 2: case 16 + 3: {	/* FST(P) m32, m64 */
		u64 v = to_real(f, &x, op == 5);
		if (f->ex & ~f->cw & (FX_I | FX_O | FX_U)) { f->ex &= ~FX_C1; fin(cpu, 0, 0); return; }
		if (op == 5) { rw_ptr(cpu, s, a + 4, 4, 0); wr32(cpu, s, a, v); wr32(cpu, s, a + 4, v >> 32); } else wr32(cpu, s, a, v);
		break; }
	case 8 + 2: case 8 + 3: case 24 + 2: case 24 + 3: case 24 + 7: {	/* FIST(P) */
		u64 v = to_int(f, &x, g == 7 ? 64 : op == 3 ? 32 : 16);
		if (none) f->ex = FX_I | FX_SF;
		if (UNMASKED_PRE()) { fin(cpu, 0, 0); return; }
		if (g == 7) { rw_ptr(cpu, s, a + 4, 4, 0); wr32(cpu, s, a, v); wr32(cpu, s, a + 4, v >> 32); }
		else if (op == 3) wr32(cpu, s, a, v);
		else wr16(cpu, s, a, v);
		break; }
	case 8 + 7:					/* FSTP m80 */
		if (UNMASKED_PRE()) { fin(cpu, 0, 0); return; }
		rw_ptr(cpu, s, a + 8, 2, 0);
		wr32(cpu, s, a, x.m); wr32(cpu, s, a + 4, x.m >> 32); wr16(cpu, s, a + 8, x.se);
		break;
	case 24 + 6: {					/* FBSTP */
		u8 b[12];
		to_bcd(f, &x, b);
		if (none) f->ex = FX_I | FX_SF;
		if (UNMASKED_PRE()) { fin(cpu, 0, 0); return; }
		rw_ptr(cpu, s, a + 8, 2, 0);
		wr32(cpu, s, a, LD32(b)); wr32(cpu, s, a + 4, LD32(b + 4)); wr16(cpu, s, a + 8, LD16(b + 8));
		break; }
	default: f->ex = 0; return;			/* no 387 instruction */
	}
	if (g != 2) pop(f);
	fin(cpu, 0, 0);
}

/* D8-DF at pc - 1; the caller has looked at EM and TS. Returns the next instruction, or this one again if it must wait */
static __attribute__((noinline)) FP const u8 *fpu_esc(CPUI386 *cpu, const u8 *pc, bool o32)
{
	Fpu *f = &cpu->fpu;
	u32 op = pc[-1] & 7, m = *pc++, g = m >> 3 & 7, a, w[7];
	Seg *s = NULL;
	f->ex = 0;
	f->ops++;
	if (m >= 0xc0) {
		if (op == 3 && g == 4) {		/* DB E0-E4: FENI FDISI (nothing on a 387), FNCLEX, FNINIT, FSETPM (nothing) */
			if (m == 0xe2) { f->sw &= 0x7f00; f->busy = 0; }
			else if (m == 0xe3) fpu_init(f);
			return pc;
		}
		if (op == 7 && m == 0xe0) { R16(AX) = sw_get(f); return pc; }	/* FNSTSW AX */
		if (must_wait(cpu)) return cpu->pc0;
		if (op == 3) return pc;
		f->fip = (u32)(cpu->pc0 - cpu->pcbase);
		f->fcs = cpu->seg[CS].sel;
		f->fop = op << 8 | m;
		fpu_reg(cpu, op, m);
		return pc;
	}
	RetV r_ = e_ea(cpu, pc, m, &s);
	a = VAL_(r_);
	pc = PC_(r_);
	if (op == 1 && g == 7) { wr16(cpu, s, a, f->cw); return pc; }			/* FNSTCW */
	if (op == 5 && g == 7) { wr16(cpu, s, a, sw_get(f)); return pc; }		/* FNSTSW */
	if (op == 1 && g == 6) {			/* FNSTENV: stores, then masks everything */
		env_put(cpu, s, a, o32);
		f->cw |= 0x3f;
		summary(cpu);
		return pc;
	}
	if (op == 5 && g == 6) {			/* FNSAVE: stores, then FNINIT */
		a = env_put(cpu, s, a, o32);
		for (int i = 0; i < 8; i++, a += 10) {
			X80 x = get(f, i);
			wr32(cpu, s, a, x.m); wr32(cpu, s, a + 4, x.m >> 32); wr16(cpu, s, a + 8, x.se);
		}
		fpu_init(f);
		return pc;
	}
	if (must_wait(cpu)) return cpu->pc0;
	if (op == 1 && g == 5) { u32 v = rd16(cpu, s, a); f->cw = (v & 0x1f3f) | 0x40; summary(cpu); return pc; }	/* FLDCW */
	if (op == 1 && g == 4) { env_get(cpu, s, a, o32, w); env_set(cpu, w, o32); return pc; }		/* FLDENV */
	if (op == 5 && g == 4) {			/* FRSTOR */
		X80 x[8];
		a = env_get(cpu, s, a, o32, w);
		for (int i = 0; i < 8; i++, a += 10) {
			x[i].m = rd32(cpu, s, a);
			x[i].m |= (u64)rd32(cpu, s, a + 4) << 32;
			x[i].se = rd16(cpu, s, a + 8);
		}
		f->top = w[1] >> 11 & 7;
		for (int i = 0; i < 8; i++) put(f, i, &x[i]);
		env_set(cpu, w, o32);
		return pc;
	}
	{	/* the pointers change only when the memory operand has not faulted; so remember them and put them in afterwards */
		u32 sw = f->sw;
		(void)sw;
		u32 ip = (u32)(cpu->pc0 - cpu->pcbase);
		fpu_mem(cpu, op, g, s, a);
		f->fip = ip;
		f->fcs = cpu->seg[CS].sel;
		f->fop = op << 8 | m;
		f->fdp = a;
		f->fds = s->sel;
	}
	return pc;
}

FP void vnb386_fpu_irq(CPUI386 *cpu, void (*fn)(void *), void *ctx) { cpu->fpu.irq = fn; cpu->fpu.irq_ctx = ctx; }
FP const u32 *vnb386_fpu_ops(CPUI386 *cpu) { return &cpu->fpu.ops; }
FP void vnb386_fpu_ready(CPUI386 *cpu) { cpu->fpu.busy = 0; }
FP void vnb386_fpu_reset(CPUI386 *cpu) { fpu_init(&cpu->fpu); }
