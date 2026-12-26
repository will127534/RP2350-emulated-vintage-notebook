/* fuzztest.c: random instructions on random states, one CPU against another. Built twice (fuzz.sh): with the reference
 * CPU it writes every state to stdout, with ours (-c) it reads them back and reports the first difference of each test.
 *   fuzz_ref -s seed -n tests [-m mode] | fuzz_new -c -s seed -n tests [-m mode] [-v]
 * Modes: 0 real, 1 protected 32-bit ring 0, 2 the same with paging, 3 ring 3 with paging, 4 virtual 8086, 5 16-bit protected
 * ring 3. A test in which the reference aborts (fault while delivering a fault) counts up to that point only, and so does one
 * in which a step takes either CPU more than 0.3 s of its own time (a REP with a huge count). Every test has a CPU of its own.
 * Compared: all registers, the step count, port and device traffic, and all of memory. One thing is let pass and counted
 * apart: the accessed bit of the page after an instruction's own page, set by us and not by the reference. Our CPU fetches
 * all bytes an instruction can have before it runs it; the reference stops at the byte where it finds the fault (#UD, #NM,
 * #GP), or leaves bytes unread that the instruction does not use. Which of the two a 386 does is not laid down: its
 * prefetch reads ahead in any case. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <setjmp.h>
#include <unistd.h>
#include <sys/time.h>
#include "i386.h"

#define MEM  0x120000
#define STEPS 12
#define GDT  0x1000
#define IDT  0x1800
#define TSS  0x2000
#define LDTB 0x2400
#define PDIR 0x3000
#define PTAB 0x4000
static u8 mem[MEM + 64], pristine[MEM];
static CPUI386 *cpu;
static uint64_t rs;
static u32 rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (u32)(rs >> 16); }
static u32 R(u32 n) { return rnd() % n; }
static u32 iohash;
static void ioh(u32 a, u32 b) { iohash = (iohash ^ a) * 0x01000193 + b; }
static u8 in8(void *o, int p) { ioh(1, p); return p * 7 + 1; }
static u16 in16(void *o, int p) { ioh(2, p); return p * 77 + 1; }
static u32 in32(void *o, int p) { ioh(4, p); return p * 7777 + 1; }
static void out8(void *o, int p, u8 v) { ioh(p + 0x10000, v); }
static void out16(void *o, int p, u16 v) { ioh(p + 0x20000, v); }
static void out32(void *o, int p, u32 v) { ioh(p + 0x40000, v); }
/* device reads are not hashed: how instruction bytes are fetched from a device is each CPU's own business */
static u8 mr8(void *o, uword a) { return a * 5 ^ a >> 7; }
static u16 mr16(void *o, uword a) { return mr8(o, a) | mr8(o, a + 1) << 8; }
static u32 mr32(void *o, uword a) { return mr16(o, a) | (u32)mr16(o, a + 2) << 16; }
static void mw8(void *o, uword a, u8 v) { ioh(a, v); }
static void mw16(void *o, uword a, u16 v) { ioh(a + 1, v); }
static void mw32(void *o, uword a, u32 v) { ioh(a + 2, v); }
static int irq(void *o) { return 0x41; }
static void newcpu(void)
{
	CPU_CB *cb;
	if (cpu) cpui386_delete(cpu);
	cpu = cpui386_new(3, (char *)mem, MEM, &cb);
	cb->pic_read_irq = irq;
	cb->io_read8 = in8; cb->io_read16 = in16; cb->io_read32 = in32;
	cb->io_write8 = out8; cb->io_write16 = out16; cb->io_write32 = out32;
	cb->iomem_read8 = mr8; cb->iomem_read16 = mr16; cb->iomem_read32 = mr32;
	cb->iomem_write8 = mw8; cb->iomem_write16 = mw16; cb->iomem_write32 = mw32;
}
static void timer(long us)	/* the CPU time of this program, so that a busy computer changes nothing */
{
	struct itimerval v = { { 0, 0 }, { 0, us } };
	setitimer(ITIMER_VIRTUAL, &v, 0);
}

static sigjmp_buf jb;
static void bad(int s) { siglongjmp(jb, s); }

static void w32(u32 a, u32 v) { memcpy(pristine + a, &v, 4); }
static void desc(u32 at, u32 base, u32 lim, u32 attr)	/* attr: bits 8-23 of word 2 */
{
	w32(at, (lim & 0xffff) | base << 16);
	w32(at + 4, ((base >> 16) & 0xff) | (attr & 0xf0ff) << 8 | (lim & 0xf0000) | (base & 0xff000000));
}
static void gate(u32 at, u32 sel, u32 off, u32 type, u32 cnt)
{
	w32(at, sel << 16 | (off & 0xffff));
	w32(at + 4, (off & 0xffff0000) | type << 8 | cnt);
}
enum { S_C32 = 0x08, S_D32 = 0x10, S_C16 = 0x18, S_D16 = 0x20, S_UC32 = 0x28, S_UD32 = 0x30, S_UC16 = 0x38, S_UD16 = 0x40, S_TSS = 0x48,
       S_LDT = 0x50, S_CONF = 0x58, S_NP = 0x60, S_G32 = 0x68, S_G16 = 0x70, S_RO = 0x78, S_XO = 0x80, S_TSS16 = 0x88, S_GSAME = 0x90, S_DOWN = 0x98 };
static void setup(void)
{
	for (u32 i = 0; i < MEM; i += 4) { u32 v = rnd(); if (R(3) == 0) v = R(256); memcpy(pristine + i, &v, 4); }
	memset(pristine + GDT, 0, PTAB + 0x1000 - GDT);
	desc(GDT + S_C32, 0, 0xfffff, 0xc09b); desc(GDT + S_D32, 0, 0xfffff, 0xc093);
	desc(GDT + S_C16, 0x20000, 0xffff, 0x009b); desc(GDT + S_D16, 0x30000, 0xffff, 0x0093);
	desc(GDT + S_UC32, 0, 0xfffff, 0xc0fb); desc(GDT + S_UD32, 0, 0xfffff, 0xc0f3);
	desc(GDT + S_UC16, 0x20000, 0xffff, 0x00fb); desc(GDT + S_UD16, 0x30000, 0xffff, 0x00f3);
	desc(GDT + S_TSS, TSS, 0x2ff, 0x008b); desc(GDT + S_LDT, LDTB, 0xff, 0x0082);
	desc(GDT + S_CONF, 0, 0xfffff, 0xc09f); desc(GDT + S_NP, 0, 0xfffff, 0xc073);
	gate(GDT + S_G32, S_C32, 0x22000, 0xec, 3); gate(GDT + S_G16, S_C16, 0x2100, 0xe4, 2);
	desc(GDT + S_RO, 0, 0xfffff, 0xc0f1); desc(GDT + S_XO, 0, 0xfffff, 0xc0f9);
	desc(GDT + S_TSS16, TSS + 0x300, 0x2b, 0x0081); gate(GDT + S_GSAME, S_UC32, 0x23000, 0xec, 1);
	desc(GDT + S_DOWN, 0x10000, 0xfff, 0x40f7);
	for (int i = 0; i < 16; i++) memcpy(pristine + LDTB + i * 8, pristine + GDT + i * 8, 8);
	for (int i = 0; i < 256; i++) {
		static const u8 ty[8] = { 0xee, 0xef, 0x8e, 0xee, 0xef, 0xe6, 0xe7, 0xee };
		int t = i < 32 ? 0x8e | (i & 1) : ty[i & 7];
		if (t == 0xe6 || t == 0xe7) gate(IDT + i * 8, S_C16, 0x2000 + i * 16, t, 0);
		else gate(IDT + i * 8, (i & 15) == 9 ? S_CONF : S_C32, 0x24000 + i * 16, t, 0);
	}
	w32(TSS + 4, 0x3f000); w32(TSS + 8, S_D32); w32(TSS + 12, 0x3e000); w32(TSS + 16, S_D32 | 1);
	w32(TSS + 102, 0x00800000 >> 16 | 0x80);
	for (u32 i = 0x80; i < 0x2ff; i++) pristine[TSS + i] = R(3) ? 0 : R(256);
}
static void pages(void)
{
	memset(pristine + PDIR, 0, 0x2000);
	w32(PDIR, PTAB | (R(12) ? 7 : 1 + R(7)));
	w32(PDIR + 4, PTAB | 7);
	for (u32 i = 0; i < 1024; i++) {
		u32 pa = i < MEM / 4096 ? i : R(MEM / 4096), f = 7;
		if (i >= 0x40 && i < 0x100 && R(3) == 0) f = R(8);
		if (i >= 0x40 && i < 0xa0 && R(4) == 0) pa = 0x40 + R(0x60);
		if (i < 8) f = 3;
		/* The page directory and the page table are not mapped anywhere, so no instruction and no exception frame can
		 * write into them. A changed entry that is not flushed is seen old by one CPU and new by the other, by the size
		 * and the rules of each one's TLB: not an error (../cosim/CONTRACT.md, section 7), but it would count as one here. */
		if (pa == PDIR >> 12 || pa == PTAB >> 12) f = 0;
		w32(PTAB + i * 4, pa << 12 | f);
	}
}
/* one random instruction at p; returns bytes written */
static int insn(u8 *p, int mode)
{
	static const u8 two[] = { 0x02, 0x03, 0x90, 0x92, 0x94, 0x9c, 0x9f, 0xa0, 0xa1, 0xa3, 0xa4, 0xa5, 0xa8, 0xa9, 0xab, 0xac, 0xad, 0xaf, 0xb0, 0xb1, 0xb2,
		0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf, 0xc0, 0xc1, 0xc8, 0xcd, 0x00, 0x01, 0x20, 0x80, 0x84, 0x8a, 0x8d,
		0x9a, 0x06, 0x09, 0x21, 0x23, 0x44, 0x4c, 0x42 };
	int n = 0;
	while (R(5) == 0) {
		static const u8 pf[] = { 0x66, 0x67, 0x66, 0x67, 0x26, 0x2e, 0x36, 0x3e, 0x64, 0x65, 0xf2, 0xf3, 0xf0 };
		p[n++] = pf[R(sizeof pf)];
	}
	u32 op = R(256);
	if (R(16) == 0) op = (const u8[]){ 0xcf, 0xcb, 0xca, 0xea, 0x9a, 0x9d, 0x8e, 0x07, 0x17, 0xc4 }[R(10)];
	if (R(14) == 0 && op != 0x8e) { if (R(2)) p[n++] = 0xf2 + R(2); op = (const u8[]){ 0xa4, 0xa5, 0xa6, 0xa7, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf, 0x6c, 0x6d, 0x6e, 0x6f }[R(14)]; }
	if (op == 0x0f || R(6) == 0) { p[n++] = 0x0f; op = two[R(sizeof two)]; }
	if (op == 0xf4 && R(8)) op = 0x90;
	p[n++] = op;
	u32 m = rnd();
	if (R(3) == 0) m |= 0xc0;
	if (n >= 2 && p[n - 2] == 0x0f && op == 0x01) { if ((m & 0x30) == 0x10) m ^= 0x20; if ((m & 0x38) == 0x30) m ^= 0x10; }	/* no LGDT LIDT LMSW */
	if ((op == 0x8e || op == 0x8c) && (m & 0x30) == 0x30) m ^= 0x30;	/* segment registers 6, 7: #UD on a 386, not on the reference */
	if (op == 0x63) m |= 0xc0;	/* ARPL to memory: the reference does not translate it as a write */
	p[n] = m;
	for (int i = 1; i < 11; i++) p[n + i] = rnd();
	if (R(2)) { p[n + 2] = R(4); p[n + 3] = p[n + 4] = 0; }	/* small displacements and immediates */
	if (op == 0xc8) p[n + 2] = 0;				/* ENTER: the reference is wrong for levels > 0 */
	if (op == 0x9a || op == 0xea) {
		static const u8 sl[] = { S_C32, S_C16, S_UC32, S_UC16, S_CONF, S_G32, S_G16, S_NP, S_GSAME, S_D32, 0x3, 0xf8 };
		p[n] = rnd(); p[n + 1] = 0x20 + R(16); p[n + 2] = 2; p[n + 3] = 0;
		u32 s = sl[R(sizeof sl)] | R(4);
		p[n + 4] = s; p[n + 5] = 0;
		if (R(2)) { p[n + 2] = s; p[n + 3] = 0; }
	}
	return n + 1 + R(4);
}
struct st { CPUI386_State s; u32 cyc, io; u8 code[16]; };
static struct st cur, want;
static int mode_arg = -1, verbose;
static u32 linpc(CPUI386_State *s, int mode) { (void)mode; return s->ip; }

static void state(int k)
{
	(void)k;
	memset(&cur, 0, sizeof cur);
	cpui386_get_state(cpu, &cur.s);
	cur.s.efer = 0;
	cur.cyc = cpui386_get_cycle(cpu);
	cur.io = iohash;
}
static u32 memsum(void)
{
	u32 h = 0;
	uint64_t *p = (uint64_t *)mem, a = 0;
	for (int i = 0; i < MEM / 8; i++) a = (a ^ p[i]) * 0x9e3779b97f4a7c15ull;
	h = (u32)(a >> 32) ^ (u32)a;
	return h;
}
#define NPTE 1024
struct sums { u32 all, rest; u8 acc[NPTE / 8 + 4]; };	/* acc: the accessed bits of the page table, then of the two directory entries */
static void memsums(struct sums *s)
{
	static u8 keep[NPTE + 2];
	memset(s, 0, sizeof *s);
	s->all = memsum();
	for (int i = 0; i < NPTE + 2; i++) {
		u8 *e = i < NPTE ? mem + PTAB + i * 4 : mem + PDIR + (i - NPTE) * 4;
		keep[i] = *e;
		if (*e & 0x20) s->acc[i >> 3] |= 1 << (i & 7);
		*e &= ~0x20;
	}
	s->rest = memsum();
	for (int i = 0; i < NPTE + 2; i++) *(i < NPTE ? mem + PTAB + i * 4 : mem + PDIR + (i - NPTE) * 4) = keep[i];
}
/* linear address of the instruction at CS:EIP of a state; the descriptor as the test began (pristine) */
static u32 lin_ip(const CPUI386_State *s)
{
	u32 sel = s->seg[1];
	if (!(s->cr0 & 1) || (s->flags & 0x20000)) return (sel << 4) + s->ip;
	const u8 *e = pristine + (sel & 4 ? LDTB : GDT) + (sel & 0xf8);
	return (e[2] | e[3] << 8 | e[4] << 16 | (u32)e[7] << 24) + s->ip;
}
/* Do the accessed bits differ only where that is let pass (see the top)? ours has the bit, the reference has not, and the
 * page follows the page of an instruction of this step: known from EIP when the step was one instruction (two after STI or
 * MOV SS), else taken to be so when the page before is accessed on both sides. A page let pass once stays so for the test. */
static u8 passed[NPTE + 2];
static int acc_pass(const struct sums *ours, const struct sums *ref, const CPUI386_State *prev, int k, int batch)
{
	u32 e = lin_ip(prev) >> 12;
	int n = 0;
	for (int i = 0; i < NPTE + 2; i++) {
		int o = ours->acc[i >> 3] >> (i & 7) & 1, r = ref->acc[i >> 3] >> (i & 7) & 1;
		if (o == r) continue;
		if (!o) return 0;
		if (!passed[i]) {
			if (!k) return 0;
			if (i >= NPTE) { if (!n) return 0; }		/* a directory entry: only together with a page of it */
			else if (batch == 1) { if (i != (int)((e + 1) & (NPTE - 1)) && i != (int)((e + 2) & (NPTE - 1))) return 0; }
			else { int b = (i - 1) & (NPTE - 1); if (!(ours->acc[b >> 3] >> (b & 7) & 1) || !(ref->acc[b >> 3] >> (b & 7) & 1)) return 0; }
			passed[i] = 1;
		}
		n++;
	}
	return n;
}
static void show(const char *t, struct st *x)
{
	fprintf(stderr, "  %-5s", t);
	for (int i = 0; i < 8; i++) fprintf(stderr, " %08x", x->s.gpr[i]);
	fprintf(stderr, "\n        eip %08x fl %08x seg", x->s.ip, x->s.flags);
	for (int i = 0; i < 8; i++) fprintf(stderr, " %04x", x->s.seg[i]);
	fprintf(stderr, " cr0 %x cr2 %08x cyc %u io %08x gdt %x/%x idt %x/%x\n", x->s.cr0, x->s.cr2, x->cyc, x->io, x->s.gdt_base, x->s.gdt_limit, x->s.idt_base, x->s.idt_limit);
}
int main(int argc, char **argv)
{
	uint64_t seed = 1;
	long n = 1000, from = 0, fails = 0, aborted = 0, steps = 0, faults = 0, accs = 0;
	int cmp = 0, o, maxfail = 10, dk = 0;
	long dt = -1;
	while ((o = getopt(argc, argv, "s:n:m:f:cvx:d:")) != -1) switch (o) {
	case 's': seed = strtoull(optarg, 0, 0); break;
	case 'n': n = atol(optarg); break;
	case 'm': mode_arg = atoi(optarg); break;
	case 'f': from = atol(optarg); break;
	case 'c': cmp = 1; break;
	case 'd': dt = atol(optarg); dk = atoi(strchr(optarg, ':') + 1); break;
	case 'v': verbose = 1; break;
	case 'x': maxfail = atoi(optarg); break;
	}
	if (!cmp) { freopen("/dev/null", "w", stderr); }
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = bad;
	sa.sa_flags = SA_NODEFER;
	sigaction(SIGABRT, &sa, 0); sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGVTALRM, &sa, 0);
	static char obuf[1 << 20];
	setvbuf(cmp ? stdin : stdout, obuf, _IOFBF, sizeof obuf);
	for (long t = from; t < n; t++) {
		rs = (seed * 1000003 + t) * 0x9e3779b97f4a7c15ull | 1;
		for (int i = 0; i < 4; i++) rnd();
		int mode = mode_arg >= 0 ? mode_arg : (int)R(6);
		if (t == from || t % 64 == 0) {
			uint64_t keep = rs;
			rs = (seed + t / 64) * 0x9e3779b97f4a7c15ull | 1;
			setup();
			rs = keep;
		}
		if (mode >= 2) pages();
		/* code: EIP 0x20000.. linear, in 16-bit modes offset 0.. of a segment based there */
		u32 start = 0x20000 + (R(4) == 0 ? 0xff0 + R(16) : R(0xf00)), at = start;
		for (int i = 0; i < STEPS + 4; i++) at += insn(pristine + at, mode);
		memcpy(mem, pristine, MEM);
		/* registers */
		CPUI386_State s;
		memset(&s, 0, sizeof s);
		for (int i = 0; i < 8; i++) {
			u32 k = R(6);
			s.gpr[i] = k == 0 ? rnd() : k == 1 ? R(64) : k == 2 ? 0u - R(64) : k == 3 ? 0x40000 + R(0x60000) : 0x50000 + (R(0x40) << 12) - R(8);
		}
		if (mode == 0 || mode == 4 || mode == 5) for (int i = 0; i < 8; i++) if (R(3)) s.gpr[i] &= 0xffff;
		if (R(2)) s.gpr[1] = R(40);
		s.gpr[4] = mode == 0 || mode == 4 || mode == 5 ? 0x8000 + R(0x100) : 0x58000 + R(0x2000);
		s.flags = 2 | (rnd() & 0xcd5) | (R(2) ? 0x200 : 0);
		s.gdt_base = GDT; s.gdt_limit = 0xff; s.idt_base = IDT; s.idt_limit = 0x7ff;
		if (mode == 0) { s.idt_base = 0; s.idt_limit = 0x3ff; }
		s.cr3 = PDIR;
		s.cr0 = (mode ? 1 : 0) | (mode >= 2 ? 0x80000000u : 0) | (R(10) == 0 ? 0x10000 : 0) | (R(4) ? 0 : 4);
		s.ip = start;
		if (mode == 0 || mode == 4 || mode == 5) s.ip -= 0x20000;
		int cs = mode == 1 || mode == 2 ? S_C32 : mode == 3 ? S_UC32 | 3 : mode == 5 ? S_UC16 | 3 : 0x2000;
		int ds = mode == 1 || mode == 2 ? S_D32 : mode == 3 ? S_UD32 | 3 : S_UD16 | 3;
		if (mode == 4) s.flags |= 0x20000;
		if (mode >= 3) s.flags |= (R(2) ? 3 : R(4)) << 12;
		iohash = 0;
		static int sk, got, let;	/* the step done last; records of this test read so far; an accessed bit was let pass */
		sk = got = let = 0;
		memset(passed, 0, sizeof passed);
		newcpu();	/* a CPU of its own for every test: nothing is left over from the test before (a waiting interrupt, or
				 * whatever a step that was cut off left behind), so a test gives the same result run alone (-f) */
		long c0 = cpui386_get_cycle(cpu);
		int sig = sigsetjmp(jb, 1), k = 0;
		if (!sig) {
			CPUI386_State z = s;
			z.flags &= ~0x20000u; z.cr0 &= 0x7fffffff;
			if (!mode) z.cr0 &= ~1u;
			cpui386_reset(cpu);
			cpui386_set_state(cpu, &z);
			if (mode) { cpui386_load_seg(cpu, 7, S_TSS); cpui386_load_seg(cpu, 6, S_LDT); }
			u32 ldt = LDTB, tr = TSS; (void)ldt; (void)tr;
			if (mode == 4 || mode == 0) {
				static u16 v[6];
				for (int i = 0; i < 6; i++) v[i] = R(3) ? 0x1000 * (4 + R(6)) + R(16) : R(0xc000);
				v[1] = cs; v[2] = 0x4000 + R(0x1000);
				if (mode == 4) {	/* get there as an operating system does: IRETD from ring 0 */
					u32 sp = 0x3f000, f[9] = { s.ip, cs, s.flags, s.gpr[4], v[2], v[0], v[3], v[4], v[5] };
					memcpy(mem + sp, f, sizeof f);
					memcpy(mem + 0x3f100, "\xcf", 1);
					CPUI386_State q = s;
					q.flags = 2; q.ip = 0x3f100; q.gpr[4] = sp;
					for (int i = 0; i < 6; i++) q.seg[i] = i == 1 ? S_C32 : S_D32;
					q.seg[6] = S_LDT; q.seg[7] = S_TSS;
					cpui386_set_state(cpu, &q);
					cpui386_load_seg(cpu, 1, S_C32); cpui386_load_seg(cpu, 2, S_D32);
					cpui386_load_seg(cpu, 7, S_TSS); cpui386_load_seg(cpu, 6, S_LDT);
					cpui386_step(cpu, 1);
				} else for (int i = 0; i < 6; i++) cpui386_load_seg(cpu, i, v[i]);
			} else {
				if (mode >= 2) {	/* paging on: set_state with cr0, then real descriptors */
					for (int i = 0; i < 8; i++) z.seg[i] = i == 1 ? S_C32 : i == 6 ? S_LDT : i == 7 ? S_TSS : S_D32;
					z.cr0 = s.cr0;
					cpui386_set_state(cpu, &z);
					cpui386_load_seg(cpu, 7, S_TSS); cpui386_load_seg(cpu, 6, S_LDT);
				}
				static const u8 dsl[] = { S_D32, S_UD32 | 3, S_UD16 | 3, S_D16, S_RO | 3, 0, S_UD32 | 3 | 4, S_CONF };
				cpui386_load_seg(cpu, 1, cs);
				cpui386_load_seg(cpu, 2, ds);
				cpui386_load_seg(cpu, 3, ds);
				cpui386_load_seg(cpu, 0, ds);
				cpui386_load_seg(cpu, 4, dsl[R(8)]);
				cpui386_load_seg(cpu, 5, dsl[R(8)]);
			}
		}
		if (!sig) {
			state(0); cur.cyc -= c0;
			int fail = 0;
			for (k = 0; k <= STEPS; k++) {
				struct st prev = cur;
				int batch = 1;
				if (k) {
					batch = R(6) == 0 ? 1 + R(3) : 1;
					if (R(20) == 0) cpui386_raise_irq(cpu);
					timer(300000);
					cpui386_step(cpu, batch);
					timer(0);
					state(k); cur.cyc -= c0;
					if (cur.s.idt_base && cur.s.ip >= 0x24000 && cur.s.ip < 0x25000) faults++;
				}
				sk = k;
				u32 tag = 1;
				struct sums m, m2;
				memsums(&m);
				if (t == dt && k == dk) { FILE *f = fopen(cmp ? "/dev/shm/fz_new" : "/dev/shm/fz_ref", "wb"); fwrite(mem, 1, MEM, f); fclose(f); }
				if (!cmp) { fwrite(&tag, 4, 1, stdout); fwrite(&cur, sizeof cur, 1, stdout); fwrite(&m, sizeof m, 1, stdout); continue; }
				if (fread(&tag, 4, 1, stdin) != 1) { fprintf(stderr, "input ends\n"); return 2; }
				if (tag == 2) { aborted++; break; }
				if (fread(&want, sizeof want, 1, stdin) != 1 || fread(&m2, sizeof m2, 1, stdin) != 1) return 2;
				got++;
				steps++;
				if (fail || !memcmp(&want, &cur, sizeof cur) && m.all == m2.all) continue;
				if (!memcmp(&want, &cur, sizeof cur) && m.rest == m2.rest && acc_pass(&m, &m2, &prev.s, k, batch)) {
					if (!let && verbose) {
						u32 a = lin_ip(&prev.s);
						fprintf(stderr, "test %ld mode %d step %d at %x:", t, mode, k, a);
						for (int i = 0; i < 14; i++) fprintf(stderr, " %02x", a + i < MEM ? mem[a + i] : 0);
						fprintf(stderr, "   let pass: accessed bit of the next page, now at EIP %x\n", cur.s.ip);
					}
					accs += !let; let = 1;
					continue;
				}
				{
					fail = 1;
					if (++fails <= maxfail) {
						u32 a = lin_ip(&prev.s);
						fprintf(stderr, "test %ld mode %d step %d at %x:", t, mode, k, a);
						for (int i = 0; i < 14; i++) fprintf(stderr, " %02x", a + i < MEM ? mem[a + i] : 0);
						fprintf(stderr, "%s\n", m.rest != m2.rest ? "   MEMORY differs" : m.all != m2.all ? "   ACCESSED bits differ" : "");
						show("prev", &prev); show("ref", &want); show("ours", &cur);
					}
				}
			}
		}
		timer(0);
		if (sig) {
			if (cmp && sig == SIGVTALRM) aborted++;
			else if (cmp) { fprintf(stderr, "test %ld mode %d: OUR signal %d at step %d\n", t, mode, sig, sk); fails++; }
			else { u32 tag = 2; fwrite(&tag, 4, 1, stdout); continue; }
		}
		if (cmp && sig) {	/* the records of this test that were not read yet: all of them, or up to the reference's own end */
			for (; got <= STEPS; got++) { u32 tag; struct sums m2; if (fread(&tag, 4, 1, stdin) != 1 || tag == 2) break; fread(&want, sizeof want, 1, stdin); fread(&m2, sizeof m2, 1, stdin); }
		}
	}
	if (cmp) fprintf(stderr, "seed %llu: %ld tests, %ld steps compared (%ld ended in a protected-mode handler), %ld tests cut short by an abort of the reference or a step too long, "
			 "%ld with only the next page's accessed bit ahead (let pass), %ld with a difference\n",
			 (unsigned long long)seed, n - from, steps, faults, aborted, accs, fails);
	return fails != 0;
}
