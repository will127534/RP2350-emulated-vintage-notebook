/* gencore.h: what every group of gen.c is built from: guest memory image, environments (start states), encoder, recording */
#include "vec.h"
#include <setjmp.h>
#include <signal.h>
#include <sys/time.h>
#include <unistd.h>
typedef uint64_t u64;
enum { AX, CX, DX, BX, SP, BP, SI, DI };
enum { ES, CS, SS, DS, FS, GS };
enum { CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, TF = 0x100, IF = 0x200, DF = 0x400, OF = 0x800, NT = 0x4000, VM = 0x20000, ARITH = 0x8d5 };

static u64 rs;
static u32 rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (u32)(rs >> 16); }
static u32 R(u32 n) { return rnd() % n; }

/* ---------------------------------------------------------------- the image
 * 00000 real-mode vector table (vector n -> 0060:4n)   00600 real-mode handlers   01000 GDT   02000 IDT (vector n -> 7000+4n)
 * 03000 TSS   03400 TSS to switch to   03800 16-bit TSS   03c00 LDT   04000 page directory   05000, 06000 page tables
 * 07000 handlers   07000 also stack base (offsets 1000-2000 are stack)   0c000 code (NOPs)   0e000-1ffff noise (data) */
enum { A_GDT = 0x1000, A_IDT = 0x2000, A_TSS = 0x3000, A_TSSB = 0x3400, A_TSS16 = 0x3800, A_LDT = 0x3c00, A_PD = 0x4000, A_PT0 = 0x5000, A_PT1 = 0x6000, A_HND = 0x7000 };
enum { B_SS = 0x7000, B_CS = 0xc000, B_DS = 0xf000, B_ES = 0xe000, B_FS = 0xd800, B_GS = 0xfc00 };
static uint8_t img[RAM + SLACK], shadow[RAM + SLACK];
static void w32(u32 a, u32 v) { memcpy(img + a, &v, 4); }
static u64 mkdesc(u32 base, u32 lim, u32 attr)	/* attr: access byte | G,D/B,AVL in bits 12-15 */
{
	return (u64)((lim & 0xffff) | base << 16) | (u64)(((base >> 16) & 0xff) | (attr & 0xff) << 8 | (lim & 0xf0000) | (attr & 0xf000) << 8 | (base & 0xff000000)) << 32;
}
static u64 mkgate(u32 sel, u32 off, u32 access, u32 cnt)
{
	return (u64)(sel << 16 | (off & 0xffff)) | (u64)((off & 0xffff0000) | access << 8 | cnt) << 32;
}
/* GDT: flat code/data, then code stack data es fs gs 32-bit and 16-bit, for ring 0; the same + 0x80 for ring 3 */
enum { S_FC = 0x08, S_FD = 0x10, S_C = 0x18, S_S = 0x20, S_D = 0x28, S_E = 0x30, S_F = 0x38, S_G = 0x40, S_C16 = 0x48, S_S16 = 0x50, S_D16 = 0x58,
	S_E16 = 0x60, S_F16 = 0x68, S_G16 = 0x70, R3 = 0x80, S_TSS = 0x108, S_LDT = 0x110, S_TSSB = 0x118, S_TSS16 = 0x120,
	S_C1 = 0x128, S_S1 = 0x130, S_C2 = 0x138, S_S2 = 0x140, S_CONF = 0x148, S_X = 0x180, S_Y = 0x188, S_Z = 0x190, GDT_LIM = 0x1ff };
static void put64(u32 a, u64 v) { memcpy(img + a, &v, 8); }
static void mkimage(void)
{
	rs = 0x123456789abcdefull;
	for (u32 i = 0; i < RAM; i += 4) w32(i, rnd());
	for (int i = 0; i < 256; i++) w32(i * 4, 0x00600000 | i * 4);
	static const uint8_t land[4] = { 0x50, 0x0f, 0x20, 0xc0 };	/* PUSH eAX; MOV EAX,CR0: shows code size, stack size, privilege */
	for (int i = 0; i < 256; i++) { memcpy(img + 0x600 + i * 4, land, 4); memcpy(img + A_HND + i * 4, land, 4); }
	memset(img + A_GDT, 0, 0x1000);
	for (int r = 0; r < 2; r++) {
		u32 g = A_GDT + (r ? R3 : 0), d = r ? 0x60 : 0;
		put64(g + S_FC, mkdesc(0, 0xfffff, 0xc09b | d)); put64(g + S_FD, mkdesc(0, 0xfffff, 0xc093 | d));
		static const u32 base[6] = { B_CS, B_SS, B_DS, B_ES, B_FS, B_GS };
		for (int i = 0; i < 6; i++) {
			put64(g + S_C + i * 8, mkdesc(base[i], 0xfffff, (i ? 0xc093 : 0xc09b) | d));
			put64(g + S_C16 + i * 8, mkdesc(base[i], 0xffff, (i ? 0x93 : 0x9b) | d));
		}
	}
	put64(A_GDT + S_TSS, mkdesc(A_TSS, 0x187, 0x8b)); put64(A_GDT + S_LDT, mkdesc(A_LDT, 0xff, 0x82));
	put64(A_GDT + S_TSSB, mkdesc(A_TSSB, 0x67, 0x89)); put64(A_GDT + S_TSS16, mkdesc(A_TSS16, 0x2b, 0x81));
	put64(A_GDT + S_C1, mkdesc(0, 0xfffff, 0xc0bb)); put64(A_GDT + S_S1, mkdesc(B_SS, 0xfffff, 0xc0b3));
	put64(A_GDT + S_C2, mkdesc(0, 0xfffff, 0xc0db)); put64(A_GDT + S_S2, mkdesc(B_SS, 0xfffff, 0xc0d3));
	put64(A_GDT + S_CONF, mkdesc(0, 0xfffff, 0xc09f));
	memcpy(img + A_LDT, img + A_GDT, 0x100);
	for (int i = 0; i < 256; i++) put64(A_IDT + i * 8, mkgate(S_FC, A_HND + i * 4, i >= 0x20 || (i >= 3 && i <= 5) ? 0xee : 0x8e, 0));
	memset(img + A_TSS, 0, 0x88);
	w32(A_TSS + 4, 0x1800); w32(A_TSS + 8, S_S); w32(A_TSS + 12, 0x1600); w32(A_TSS + 16, S_S1 | 1); w32(A_TSS + 20, 0x1400); w32(A_TSS + 24, S_S2 | 2);
	w32(A_TSS + 0x64, 0x00880000);	/* I/O bitmap: ports 0-7ff, noise */
	memset(img + A_TSSB, 0, 0x68);
	w32(A_TSSB + 4, 0x1700); w32(A_TSSB + 8, S_S); w32(A_TSSB + 0x1c, A_PD); w32(A_TSSB + 0x20, A_HND + 0x80 * 4); w32(A_TSSB + 0x24, 0x46);
	for (int i = 0; i < 8; i++) w32(A_TSSB + 0x28 + i * 4, i == 4 ? 0x1f00 : 0x11110000 + i * 0x1111);
	w32(A_TSSB + 0x48, S_E); w32(A_TSSB + 0x4c, S_FC); w32(A_TSSB + 0x50, S_S); w32(A_TSSB + 0x54, S_D); w32(A_TSSB + 0x58, S_F); w32(A_TSSB + 0x5c, S_G);
	w32(A_TSSB + 0x60, S_LDT); w32(A_TSSB + 0x64, 0x00680000);
	/* paging: page 0-1f as they are; 40-4b -> 0-b, 4c-5f -> 1f..c (neighbours are never neighbours in memory);
	 * 60-7f -> 10 + (5n & f), 80-9f as linear (nothing there), a0-ff device memory; the second table: 400000 + n pages like 60-7f */
	memset(img + A_PD, 0, 0x3000);
	w32(A_PD, A_PT0 | 0x27); w32(A_PD + 4, A_PT1 | 0x27);
	for (u32 i = 0; i < 0x20; i++) {
		w32(A_PT0 + i * 4, i << 12 | 0x27);
		w32(A_PT0 + (0x40 + i) * 4, (i < 0xc ? i : 0x2b - i) << 12 | 0x27);
		w32(A_PT0 + (0x60 + i) * 4, (0x10 + (i * 5 & 15)) << 12 | 0x27);
		w32(A_PT1 + i * 4, (0x10 + (i * 5 & 15)) << 12 | 0x27);
	}
	w32(A_PT0 + 4, 0x1067); w32(A_PT0 + 0x41 * 4, 0x1067);	/* the GDT's page is dirty: a CPU may write "busy", "accessed" while the state is set up */
	for (u32 i = 0x80; i < 0x100; i++) w32(A_PT0 + i * 4, i << 12 | 0x27);
	memset(img + B_CS, 0x90, 0x2000);
	memset(img + RAM, 0, SLACK);
}

/* ---------------------------------------------------------------- environments */
enum { E_REAL, E_P16, E_P32, E_FLAT, E_U16, E_U32, E_V86, E_PG, E_PGU, E_PGV, NENV };
static const char *const ename[NENV] = { "real", "pm16", "pm32", "flat32", "user16", "user32", "v86", "paged", "paged-user", "paged-v86" };
typedef struct { St st; int c16, s16, user, pg, pe; u32 base[6]; } Env;
static Env env[NENV];
static void mkenvs(void)
{
	static const u32 bases[6] = { B_ES, B_CS, B_SS, B_DS, B_FS, B_GS };
	static const int s32[6] = { S_E, S_C, S_S, S_D, S_F, S_G };
	for (int e = 0; e < NENV; e++) {
		Env *v = &env[e];
		St *s = &v->st;
		int flat = e == E_FLAT || e == E_PG || e == E_PGU, v86 = e == E_V86 || e == E_PGV, rl = e == E_REAL || v86;
		memset(v, 0, sizeof *v);
		v->pg = e >= E_PG; v->pe = e != E_REAL;
		v->c16 = v->s16 = rl || e == E_P16 || e == E_U16;
		v->user = e == E_U16 || e == E_U32 || e == E_PGU || v86;
		s->f[F_IP] = 0x100; s->f[SP] = 0x1f00;
		for (int i = 0; i < 6; i++) {
			u32 b = bases[i] + (e == E_PGV ? 0x40000 : 0);
			if (rl) s->f[F_SEG + i] = b >> 4;
			else if (flat) { b = 0; s->f[F_SEG + i] = i == CS ? S_FC : S_FD; }
			else s->f[F_SEG + i] = s32[i] + (v->c16 ? S_C16 - S_C : 0);
			if (v->user && !v86) s->f[F_SEG + i] += R3 + 3;
			v->base[i] = b;
		}
		if (flat) { s->f[F_IP] = B_CS + 0x100 + (v->pg ? 0x40000 : 0); s->f[SP] = B_SS + 0x1f00 + (v->pg ? 0x40000 : 0); }
		s->f[F_FL] = 2 | IF | (e == E_U32 || e == E_PGU || v86 ? 0x3000 : 0) | (v86 ? VM : 0);
		s->f[F_IDTL] = 0x3ff;
		if (v->pe) { s->f[F_GDTB] = A_GDT; s->f[F_GDTL] = GDT_LIM; s->f[F_IDTB] = A_IDT; s->f[F_IDTL] = 0x7ff; s->f[F_SEG + 6] = S_LDT; s->f[F_SEG + 7] = S_TSS; }
		s->f[F_CR0] = v->pe | (v->pg ? 0x80000000u : 0);
		s->f[F_CR3] = v->pg ? A_PD : 0;
	}
}

/* ---------------------------------------------------------------- the vector being made */
typedef struct { u32 addr; int len; uint8_t b[72]; } Patch;
static struct { Env *e; int en; St st; uint8_t code[64]; int n; Patch p[48]; int np; int steps, opt, irq; u32 undef, rule; int why; const char *name; } V;
static FILE *fo, *err;	/* err: the real stderr; the reference writes a lot to the other */
static long nvec, nskip_abort, nskip_setup, nskip_hang, nskip_long;
static long group_first;
#define MAXNAME 6000
static char names[MAXNAME][NAMELEN];
static int nnames, nhash[16384];
static int name_id(const char *s)
{
	u32 h = 5381;
	for (const char *p = s; *p; p++) h = h * 33 + *p;
	for (h &= 16383; nhash[h]; h = (h + 1) & 16383) if (!strncmp(names[nhash[h] - 1], s, NAMELEN - 1)) return nhash[h] - 1;
	if (nnames == MAXNAME) { fprintf(err, "too many names\n"); exit(1); }
	strncpy(names[nnames], s, NAMELEN - 1);
	nhash[h] = ++nnames;
	return nnames - 1;
}

static u32 rval(void)	/* a register value with something in it */
{
	switch (R(5)) { case 0: return R(256); case 1: return 0u - R(256); case 2: return rnd() & 0xffff; default: return rnd(); }
}
static void nv(int e, const char *name)
{
	V.e = &env[e]; V.en = e; V.st = env[e].st; V.n = V.np = 0; V.steps = 1; V.opt = 0; V.undef = 0; V.rule = ~0u; V.why = 0; V.irq = 0x60; V.name = name;
	for (int i = 0; i < 8; i++) if (i != SP) V.st.f[i] = rval();
	V.st.f[F_FL] |= rnd() & ARITH;
}
static void b(u32 x) { V.code[V.n++] = x; }
static void w(u32 x) { b(x); b(x >> 8); }
static void d(u32 x) { w(x); w(x >> 16); }
static void iz(int os, u32 x) { if (os == 16) w(x); else d(x); }
/* prefixes that give this operand and address size here (0: the code segment's own) */
static int osz(int os) { return os ? os : V.e->c16 ? 16 : 32; }
static void pfx(int os, int as)
{
	int dflt = V.e->c16 ? 16 : 32, a = os && os != dflt, c = as && as != dflt;
	if (a && c && R(2)) { b(0x67); b(0x66); return; }
	if (a) b(0x66);
	if (c) b(0x67);
}
static const uint8_t segpfx[6] = { 0x26, 0x2e, 0x36, 0x3e, 0x64, 0x65 };
static u32 phys(u32 lin)	/* by the frames of the image; no group moves a frame */
{
	if (!V.e->pg) return lin;
	u32 pde, pte = 0;
	memcpy(&pde, img + A_PD + (lin >> 22) * 4, 4);
	if (pde & 1) memcpy(&pte, img + (pde & 0xffff000) + ((lin >> 12) & 1023) * 4, 4);
	return (pte & 1) ? (pte & ~0xfffu) | (lin & 0xfff) : 0xffffffffu;
}
static void patchp(u32 pa, const void *p, int len)	/* physical */
{
	if (pa >= RAM || pa + len > RAM) return;
	if (V.np == 48 || len > 72) { fprintf(err, "patch overflow: %s\n", V.name); exit(1); }
	V.p[V.np].addr = pa; V.p[V.np].len = len; memcpy(V.p[V.np++].b, p, len);
}
static void patch(u32 lin, const void *p, int len)
{
	const uint8_t *q = p;
	while (len) { int k = 0x1000 - (lin & 0xfff); if (k > len) k = len; patchp(phys(lin), q, k); q += k; lin += k; len -= k; }
}
static void patch32(u32 lin, u32 v) { patch(lin, &v, 4); }
static void patchsz(u32 lin, u32 v, int bytes) { patch(lin, &v, bytes); }
static void gdt(int sel, u64 desc) { patchp(A_GDT + (sel & ~7), &desc, 8); }
static void idt(int no, u64 gate) { patchp(A_IDT + no * 8, &gate, 8); }
static void pte(u32 page, u32 flags) { u32 v; memcpy(&v, img + A_PT0 + page * 4, 4); v = (v & ~0xfffu) | flags; patchp(A_PT0 + page * 4, &v, 4); }
static u32 slin(u32 off) { return V.e->base[SS] + off; }	/* of the environment's own stack segment */

static sigjmp_buf jb;
static volatile int inrun;
static void onsig(int s) { if (inrun) { inrun = 0; siglongjmp(jb, s); } if (s != SIGALRM) _exit(99); }
static volatile long tick_vec; static volatile int ticks;
static void onalrm(int s) { if (tick_vec == nvec) { if (++ticks >= 5) { ticks = 0; onsig(s); } } else { tick_vec = nvec; ticks = 0; } }
static void init_gen(void)
{
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_flags = SA_NODEFER; sa.sa_handler = onsig;
	sigaction(SIGABRT, &sa, 0); sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGFPE, &sa, 0);
	sa.sa_handler = onalrm; sigaction(SIGALRM, &sa, 0);
	struct itimerval t = { { 0, 100000 }, { 0, 100000 } };
	setitimer(ITIMER_REAL, &t, 0);
	new_mem(); mkimage(); mkenvs(); new_cpu();
	memcpy(mem, img, RAM + SLACK); memcpy(shadow, img, RAM + SLACK);
}
static int putmask(uint8_t **o, const St *a, const St *base, uint32_t *mask)
{
	*mask = 0;
	for (int i = 0; i < NF; i++) if (a->f[i] != base->f[i]) { *mask |= 1u << i; memcpy(*o, &a->f[i], 4); *o += 4; }
	return 0;
}
static int last_exc;	/* of the vector just recorded, -2 when it was dropped */
/* known deviations of the reference that can be seen from the instruction and its result */
static int autowhy(int ex, const St *out)
{
	const uint8_t *c = V.code; int i = 0, os = V.e->c16 ? 16 : 32, rm = !V.e->pe || (V.st.f[F_FL] & VM);
	if (ex != 0xff && cpui386_get_excerr(cpu) >> 16) return W_ERRHI;
	for (; i < V.n && ((c[i] & 0xe7) == 0x26 || (c[i] >= 0x64 && c[i] <= 0x67) || c[i] == 0xf0 || c[i] == 0xf2 || c[i] == 0xf3); i++) if (c[i] == 0x66) os = V.e->c16 ? 32 : 16;
	int op = c[i], m = c[i + 1];
	if (op == 0x8e && ((m >> 3 & 7) > 5 || (m >> 3 & 7) == 1) && m < 0xc0 && (ex == 14 || (nio && !(io[0].kind & 16)))) return W_UD;
	if (op == 0x61 && ex == 14 && out->f[F_CR2] == V.e->base[SS] + V.st.f[SP] + 4 * os / 8) return W_POPA;
	if (op != 0x0f) return 0;
	op = m; m = c[i + 2];
	if (rm && op == 0 && ex != 6 && m >= 0xc0) return W_UD;	/* SLDT STR LLDT LTR do not exist there */
	if (rm && (op == 0 || op == 2 || op == 3) && m < 0xc0) return ex == 6 && (!nio || (io[0].kind & 16)) ? 0 : W_UD;
	if ((op == 0xab || op == 0xb3 || op == 0xbb || (op == 0xba && (m >> 3 & 7) > 4)) && m < 0xc0 && nio >= 3 && !memcmp(&io[0], &io[1], sizeof io[0])) return W_BTX;
	return 0;
}
/* run on the reference, write the vector. A vector on which the reference gives up (double fault) is dropped. */
static void go(void)
{
	static uint8_t buf[65536];
	Rec *r = (Rec *)buf;
	uint8_t *o = buf + sizeof(Rec);
	St out;
	u32 ip = V.e->base[CS] + V.st.f[F_IP];
	last_exc = -2;
	patch(ip, V.code, V.n);
	for (int i = 0; i < V.np; i++) { memcpy(mem + V.p[i].addr, V.p[i].b, V.p[i].len); memcpy(shadow + V.p[i].addr, V.p[i].b, V.p[i].len); }
	int cyc, sig = sigsetjmp(jb, 1);
	if (!sig) { inrun = 1; cyc = run_state(&V.st, V.steps, V.opt, V.irq, &out); inrun = 0; }
	if (sig || cyc < 0 || nio > 100) {
		if (sig == SIGALRM) nskip_hang++; else if (sig) nskip_abort++; else nskip_setup++;
		new_cpu();
		memcpy(mem, img, RAM + SLACK); memcpy(shadow, img, RAM + SLACK);
		return;
	}
	memset(r, 0, sizeof *r);
	r->name = name_id(V.name); r->opt = V.opt; r->undef = V.undef; r->env = V.en; r->steps = V.steps; r->irq = V.irq; r->ilen = V.n; r->cycles = cyc;
	int ex = cpui386_get_excno(cpu);
	r->exc = ex; r->excerr = ex == 0xff ? 0 : cpui386_get_excerr(cpu);
	last_exc = ex == 0xff ? -1 : ex;
	if (V.rule != ~0u && (ex == 0xff ? 0 : (u32)ex << 16 | (r->excerr & 0xffff)) != V.rule) r->why = V.why && ex != 0xff ? V.why : W_CHECK;
	else if (V.rule == ~0u) r->why = V.why;
	if (!r->why) r->why = autowhy(ex, &out);
	if (!r->why && ((V.st.f[F_FL] & TF) || (V.steps > 1 && (out.f[F_FL] & TF)))) r->why = W_TF;
	r->man = 0xfe;
	if (r->why) {
		r->opt |= O_LAX;
		if (V.rule != ~0u && r->why != W_TF) { r->man = V.rule ? V.rule >> 16 : 0xff; r->manerr = V.rule; }
		else if (r->why == W_ERRHI) { r->man = ex; r->manerr = r->excerr; }
		else if (r->why == W_UD) r->man = 6;
		else if (r->why == W_TF && V.steps == 1 && (V.st.f[F_FL] & TF) && ex == 0xff && !(V.opt & O_IRQ) && V.code[0] != 0x8e && V.code[0] != 0x17 && (V.code[0] & 0xfc) != 0xcc && V.code[0] != 0xea && V.code[0] != 0x9a) r->man = 1;
	}
	uint32_t m;
	putmask(&o, &V.st, &V.e->st, &m); r->inmask = m;
	putmask(&o, &out, &V.st, &m); r->outmask = m;
	r->nin = V.np;
	for (int i = 0; i < V.np; i++) { u32 a = V.p[i].addr | V.p[i].len << 24; memcpy(o, &a, 4); memcpy(o + 4, V.p[i].b, V.p[i].len); o += 4 + V.p[i].len; }
	int nout = 0;
	for (u32 a = 0; a < RAM + SLACK; a += 64) {
		if (!memcmp(mem + a, shadow + a, 64)) continue;
		for (u32 i = a; i < a + 64; i++) {
			if (mem[i] == shadow[i]) continue;
			u32 n = 1;
			while (i + n < a + 64 && mem[i + n] != shadow[i + n]) n++;
			u32 h = i | n << 24;
			if (o - buf < 60000) { memcpy(o, &h, 4); memcpy(o + 4, mem + i, n); o += 4 + n; nout++; }
			i += n;
		}
	}
	if (o - buf > 50000) { nskip_long++; new_cpu(); memcpy(mem, img, RAM + SLACK); memcpy(shadow, img, RAM + SLACK); last_exc = -2; return; }
	r->nout = nout;
	r->nio = nio;
	memcpy(o, io, nio * sizeof(IoEv)); o += nio * sizeof(IoEv);
	if (V.opt & O_PROBE) {
		uint32_t pv[6];
		int k = probe(pv);
		memcpy(o, pv, 24); o[24] = k; o += 25;
		memcpy(mem, img, RAM + SLACK); memcpy(shadow, img, RAM + SLACK);
	} else {	/* undo */
		uint8_t *q = buf + sizeof(Rec) + 4 * (__builtin_popcount(r->inmask) + __builtin_popcount(r->outmask));
		for (int i = 0; i < V.np + nout; i++) {
			u32 h; memcpy(&h, q, 4);
			u32 a = h & 0xffffff, n = h >> 24;
			memcpy(mem + a, img + a, n); memcpy(shadow + a, img + a, n);
			q += 4 + n;
		}
	}
	if (V.opt & O_IRQ) { cpui386_delete(cpu); new_cpu(); }
	if (o - buf > 60000) { fprintf(err, "vector too long: %s\n", V.name); exit(1); }
	r->len = o - buf;
	fwrite(buf, 1, r->len, fo);
	nvec++;
}
static const char *nm(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static const char *nm(const char *fmt, ...)
{
	static char s[8][NAMELEN]; static int k;
	va_list ap;
	k = (k + 1) & 7;
	va_start(ap, fmt); vsnprintf(s[k], NAMELEN, fmt, ap); va_end(ap);
	return s[k];
}

/* ---------------------------------------------------------------- memory operands */
typedef struct { int as, mod, rm, sib; } M;
#define TARGET() (0x2000 + R(0xd000))
/* emit ModRM (SIB, displacement) for form m with the registers set so that the offset becomes target, as far as the form
 * allows; *seg gets the default segment. keep: registers (mask) not to be changed. Returns the offset. */
static u32 modrm(M m, int reg, u32 target, int *seg, int keep)
{
	u32 *g = V.st.f, disp = 0, ea;
	int dl = 0;
	b(m.mod << 6 | reg << 3 | m.rm);
	*seg = DS;
	if (m.as == 16) {
		static const int8_t r1[8] = { BX, BX, BP, BP, SI, DI, BP, BX }, r2[8] = { SI, DI, SI, DI, -1, -1, -1, -1 };
		if (m.rm == 6 && m.mod == 0) { w(target); return target & 0xffff; }
		if (m.rm == 2 || m.rm == 3 || m.rm == 6) *seg = SS;
		if (m.mod == 1) { disp = (s8)rnd(); dl = 1; } else if (m.mod == 2) { disp = rnd() & 0xffff; dl = 2; }
		int a = r1[m.rm], c = r2[m.rm];
		u32 other = c >= 0 ? g[c] : 0;
		if (!(keep >> a & 1)) g[a] = (rnd() << 16) | ((target - disp - other) & 0xffff);
		else if (c >= 0 && !(keep >> c & 1)) g[c] = (rnd() << 16) | ((target - disp - g[a]) & 0xffff);
		else if (dl == 2) disp = (target - g[a] - other) & 0xffff;
		ea = (g[a] + other + disp) & 0xffff;
		if (c >= 0) ea = (g[a] + g[c] + disp) & 0xffff;
		if (dl == 1) b(disp); else if (dl == 2) w(disp);
		return ea;
	}
	int base = m.rm, idx = -1, sc = 0;
	if (m.rm == 4) { b(m.sib); base = m.sib & 7; idx = (m.sib >> 3) & 7; sc = m.sib >> 6; if (idx == 4) idx = -1; }
	if (base == 5 && m.mod == 0) base = -1;
	if (m.mod == 1) { disp = (s8)rnd(); dl = 1; } else if (m.mod == 2) { disp = R(2) ? rnd() : R(0x1000); dl = 4; }
	if (base == 4 || base == 5) *seg = SS;
	if (base < 0) { disp = target - (idx >= 0 ? g[idx] << sc : 0); d(disp); return disp + (idx >= 0 ? g[idx] << sc : 0); }
	if (idx == base) {
		if (!(keep >> base & 1)) { if (dl == 4) disp = R(0x100); g[base] = (target - disp) / (1 + (1u << sc)); }
	} else if (!(keep >> base & 1)) g[base] = target - disp - (idx >= 0 ? g[idx] << sc : 0);
	else if (idx >= 0 && !(keep >> idx & 1) && sc == 0) g[idx] = target - disp - g[base];
	else if (dl == 4) disp = target - g[base] - (idx >= 0 ? g[idx] << sc : 0);
	ea = g[base] + disp + (idx >= 0 ? g[idx] << sc : 0);
	if (dl == 1) b(disp); else if (dl == 4) d(disp);
	return ea;
}
static M m16(int i) { M m = { 16, i >> 3, i & 7, 0 }; return m; }		/* i 0..23 */
static M m32(int i) { M m = { 32, i >> 3, i & 7, 0 }; return m; }		/* i 0..23, rm 4 excluded by the caller */
static M msib(int mod, int sib) { M m = { 32, mod, 4, sib }; return m; }
static M mdisp(int as) { M m = { as, 0, as == 16 ? 6 : 5, 0 }; return m; }
static M mrand(int as)
{
	if (as == 16) return m16(R(24));
	if (R(2)) return msib(R(3), R(256));
	M m = m32(R(24));
	if (m.rm == 4) m.sib = R(256);
	return m;
}
/* offset that suits this environment: flat ones need the linear address of the data */
static u32 tgt(u32 off) { return V.e->base[DS] ? off : off + 0x10000 + (V.e->pg ? 0x40000 : 0) - 0x2000; }
static u32 lin(int seg, u32 off) { return (V.e->pe && !(V.st.f[F_FL] & VM) ? V.e->base[seg] : V.st.f[F_SEG + seg] << 4) + off; }
