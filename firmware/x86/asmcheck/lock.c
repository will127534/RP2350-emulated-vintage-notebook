/* lock.c: the trusted build (T) and the candidate (C) of the core, both Cortex-M33 code, side by side on a recording of ../cpu/record.c.
 *
 *   lock [-o K] [-s K] [-g slices] [-j jobs] [-S seed] [-x M] file.rec       lockstep (see README.md)
 *   lock -c T|C [-n N] [-j jobs] file.rec      cost by guest opcode, one slice in N measured; raw table on stdout
 *   lock -p T|C file.rec                       one build alone: host instructions for each guest instruction, end hash
 *
 * Lockstep modes. whole: every recorded slice as one cpui386_step(n) on both. ones: the same slice as n times cpui386_step(1).
 * split: in random pieces. After every piece the complete state of both is compared, RAM at the end of each block of slices.
 * One process runs `whole' from the reset to the end; at every segment (-g) it forks children that run that segment in the other
 * modes, starting from both cores' natural state (their TLBs too). -o K, -s K: every Kth segment, 0 none.
 * Where a recorded slice ended (early after HLT, a fault ...) is taken from the table that `whole' writes from the trusted core.
 *
 * Going back: before every block a forked copy of the process waits on a pipe. If the block fails, or the process dies, the pipe
 * closes and the copy looks for the slice, the piece and the first instruction, with a fork for every trial. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "acc.h"
#include "lnx.h"
#include "compat/signal.h"
#include "compat/sys/wait.h"
ACC(T_)
ACC(C_)

typedef struct { u8 kind; u32 a, v; } Ev;
typedef struct {
	CPUI386 *cpu;
	u8 *mem;
	const u32 *p;			/* the recorded answers */
	u32 io, nio, over, saved;
	Ev log[16];
	void (*step)(CPUI386 *, int);
	void (*raise)(CPUI386 *);
	long (*cyc)(CPUI386 *);
	void (*get)(CPUI386 *, u32 *);
} Core;
static Core T, C;
static u32 Ta[A_ALL], Ca[A_ALL];
static const u32 *stream, *stream_end;
static u32 ram, slices;
static const char *fname;

/* ------------------------------------------------------------------ the recorded devices */
static u32 next(Core *c) { if (c->p >= stream_end) { c->over = 1; return 0; } return *c->p++; }
static inline void ev(Core *c, u32 kind, u32 a, u32 v)
{
	c->io = (((c->io ^ kind ^ a) * 16777619u) ^ v) * 16777619u;
	Ev *e = &c->log[c->nio++ & 15];
	e->kind = kind; e->a = a; e->v = v;
}
/* kind: size | 16 write | 32 memory-mapped | 64 string | 128 interrupt number */
static int irq(void *o) { u32 v = next(o); ev(o, 128, 0, v); return v; }
static u8 r8(void *o, int a) { u32 v = next(o); ev(o, 1, a, v); return v; }
static u16 r16(void *o, int a) { u32 v = next(o); ev(o, 2, a, v); return v; }
static u32 r32(void *o, int a) { u32 v = next(o); ev(o, 4, a, v); return v; }
static u8 m8(void *o, uword a) { u32 v = next(o); ev(o, 33, a, v); return v; }
static u16 m16(void *o, uword a) { u32 v = next(o); ev(o, 34, a, v); return v; }
static u32 m32(void *o, uword a) { u32 v = next(o); ev(o, 36, a, v); return v; }
static void w8(void *o, int a, u8 v) { ev(o, 17, a, v); }
static void w16(void *o, int a, u16 v) { ev(o, 18, a, v); }
static void w32(void *o, int a, u32 v) { ev(o, 20, a, v); }
static void n8(void *o, uword a, u8 v) { ev(o, 49, a, v); }
static void n16(void *o, uword a, u16 v) { ev(o, 50, a, v); }
static void n32(void *o, uword a, u32 v) { ev(o, 52, a, v); }
static int is(void *o, int a, uint8_t *b, int size, int count)
{
	Core *c = o;
	int n = next(c);
	ev(c, 64 | size, a, count);
	if (n > 0 && c->p + (n * size + 3) / 4 <= stream_end) { memcpy(b, c->p, n * size); c->p += (n * size + 3) / 4; }
	return n;
}
static u32 bytes_hash(const u8 *b, u32 n) { u32 h = n; while (n--) h = (h ^ *b++) * 16777619u; return h; }
static int os(void *o, int a, uint8_t *b, int size, int count)
{
	int n = next(o);
	ev(o, 80 | size, a, count);
	if (n > 0) ev(o, 80 | size, a, bytes_hash(b, n * size));
	return n;
}
static bool ms(void *o, uword a, uint8_t *b, int len) { ev(o, 112, a, bytes_hash(b, len)); return true; }

static void *guarded(size_t n)		/* memory with unreadable space around it */
{
	u8 *p = mmap(0, n + (2 << 20), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	mprotect(p + (1 << 20), n, PROT_READ | PROT_WRITE);
	return p + (1 << 20);
}
static void out(const char *f, ...);
static void setup(Core *c, int cand, const u32 *image)
{
	CPU_CB *cb;
	c->mem = guarded(ram);
	memcpy(c->mem, image, ram);
	c->p = stream;
	c->cpu = (cand ? C_cpui386_new : T_cpui386_new)(3, (char *)c->mem, ram, &cb);
	const char *bad = (cand ? C_acc_check : T_acc_check)(c->cpu, cb, c->mem);
	if (bad) {
		printf("FAIL: acc.c and the %s core do not have the same picture of struct CPUI386 (field: %s). A -D that changes the structure must reach\n"
		       "      acc.c too: put it into vnb386.h, into the extra flags, or into <folder>/acc_flags.\n", cand ? "candidate" : "trusted", bad);
		fflush(stdout); quit(3);
	}
	cb->pic = cb->io = cb->iomem = c;
	cb->pic_read_irq = irq;
	cb->io_read8 = r8; cb->io_read16 = r16; cb->io_read32 = r32;
	cb->io_write8 = w8; cb->io_write16 = w16; cb->io_write32 = w32;
	cb->io_read_string = is; cb->io_write_string = os;
	cb->iomem_read8 = m8; cb->iomem_read16 = m16; cb->iomem_read32 = m32;
	cb->iomem_write8 = n8; cb->iomem_write16 = n16; cb->iomem_write32 = n32;
	cb->iomem_write_string = ms;
	c->step = cand ? C_cpui386_step : T_cpui386_step;
	c->raise = cand ? C_cpui386_raise_irq : T_cpui386_raise_irq;
	c->cyc = cand ? C_cpui386_get_cycle : T_cpui386_get_cycle;
	c->get = cand ? C_acc_get : T_acc_get;
}

/* ------------------------------------------------------------------ stepping and comparing */
/* cpui386_step with known values in r4-r11: returns a bit for every register (and 0x1000 for sp) that comes back changed */
u32 checked_step(void (*f)(CPUI386 *, int), CPUI386 *cpu, int n);
u32 saved_sp;
__asm__(".thumb\n.syntax unified\n.global checked_step\n.thumb_func\n.type checked_step,%function\nchecked_step:\n"
	"push {r4-r11,lr}\n sub sp,#12\n ldr r3,=saved_sp\n str sp,[r3]\n mov r12,r0\n mov r0,r1\n mov r1,r2\n"
	"mov.w r4,#0xa4a4a4a4\n mov.w r5,#0xa5a5a5a5\n mov.w r6,#0xa6a6a6a6\n mov.w r7,#0xa7a7a7a7\n"
	"mov.w r8,#0xa8a8a8a8\n mov.w r9,#0xa9a9a9a9\n mov.w r10,#0xaaaaaaaa\n mov.w r11,#0xabababab\n"
	"blx r12\n ldr r3,=saved_sp\n ldr r3,[r3]\n mov r1,sp\n movs r0,#0\n"
	"cmp r1,r3\n it ne\n orrne r0,r0,#0x1000\n mov sp,r3\n"
	"cmp r4,#0xa4a4a4a4\n it ne\n orrne r0,r0,#0x10\n cmp r5,#0xa5a5a5a5\n it ne\n orrne r0,r0,#0x20\n"
	"cmp r6,#0xa6a6a6a6\n it ne\n orrne r0,r0,#0x40\n cmp r7,#0xa7a7a7a7\n it ne\n orrne r0,r0,#0x80\n"
	"cmp r8,#0xa8a8a8a8\n it ne\n orrne r0,r0,#0x100\n cmp r9,#0xa9a9a9a9\n it ne\n orrne r0,r0,#0x200\n"
	"cmp r10,#0xaaaaaaaa\n it ne\n orrne r0,r0,#0x400\n cmp r11,#0xabababab\n it ne\n orrne r0,r0,#0x800\n"
	"add sp,#12\n pop {r4-r11,pc}\n.ltorg\n");
static void cstep(int n) { C.saved |= checked_step(C.step, C.cpu, n); }

static void get(Core *c, u32 *a)
{
	c->get(c->cpu, a);
	a[A_STREAM] = (u32)(c->p - stream) | c->over << 31;
	a[A_IO] = c->io;
	a[A_SAVED] = c->saved;
}
static int same(void)
{
	get(&T, Ta); get(&C, Ca);
	u32 d = 0;
	for (int i = 0; i < A_N; i++) d |= Ta[i] ^ Ca[i];
	return !d;
}
static u32 hash(const u32 *a) { u32 h = 2166136261u; for (int i = 0; i < A_N; i++) h = (h ^ a[i]) * 16777619u; return h; }
static int ram_same(void)
{
	u32 *a = (u32 *)T.mem, *b = (u32 *)C.mem, *e = (u32 *)(T.mem + ram), d;
	__asm__ volatile("1: ldmia %0!,{r4,r5,r6,r8}\n ldmia %1!,{r9,r10,r12,lr}\n eors r4,r9\n eor r5,r5,r10\n eor r6,r6,r12\n eor r8,r8,lr\n"
			 "orrs r4,r5\n orr r6,r6,r8\n orrs r4,r6\n bne 2f\n cmp %0,%3\n bne 1b\n2: mov %2,r4\n"
			 : "+l"(a), "+l"(b), "=l"(d) : "l"(e) : "r4", "r5", "r6", "r8", "r9", "r10", "r12", "lr", "cc", "memory");
	return !d;
}

enum { WHOLE, ONES, SPLIT, NMODES };
static const char *const mname[] = { "whole slices", "one by one", "random pieces" };
typedef struct { u32 adv, hash; } Tab;
#define REPLEN 24000
static struct Shared {
	volatile u32 done, dead;	/* slices in the table; no more will come */
	u32 failed[NMODES], instr[NMODES], nslice[NMODES], pieces[NMODES], unsplit, extra, trouble, used_up;
	u32 by_mode[16];
	u32 replen[NMODES];
	char rep[NMODES][REPLEN];
	Tab tab[];
} *sh;
#define ADD(x, n) __atomic_fetch_add(&(x), n, __ATOMIC_RELAXED)
static int rmode;			/* the mode whose report out() writes */
static void out(const char *f, ...)
{
	va_list a;
	va_start(a, f);
	u32 at = sh->replen[rmode];
	int n = vsnprintf(sh->rep[rmode] + at, REPLEN - at, f, a);
	va_end(a);
	sh->replen[rmode] = at + n < REPLEN ? at + n : REPLEN - 1;
}
static u32 seed = 1, rs;
static u32 rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static void hook(int k);
static int hooked;
static int vmode(const u32 *a);

static int both(int k, int publish)
{
	if (hooked) hook(k);
	if (publish) {
		u32 c0 = T.cyc(T.cpu);
		T.step(T.cpu, k);
		get(&T, Ta);
		sh->tab[publish - 1].adv = Ta[A_CYC] - c0;
		sh->tab[publish - 1].hash = hash(Ta);
		__atomic_store_n(&sh->done, publish > (int)sh->done ? publish : sh->done, __ATOMIC_RELEASE);
	} else T.step(T.cpu, k);
	cstep(k);
	return same();
}
/* One recorded slice in the given mode. 0: a difference */
static int do_slice(int mode, u32 s)
{
	u32 w = next(&T), n = w & 0x7fffffff, np = 1;
	next(&C);
	if (w >> 31) { T.raise(T.cpu); C.raise(C.cpu); }
	if (mode == WHOLE) return both(n, s + 1);
	while (__atomic_load_n(&sh->done, __ATOMIC_ACQUIRE) <= s) { if (sh->dead) quit(0); nap(200); }
	u32 adv = sh->tab[s].adv, end = T.cyc(T.cpu) + adv, k;
	if (w >> 31) {				/* the interrupt alone; if IF is off it stays pending, and pieces would then not be neutral */
		if (!both(0, 0)) return 0;
		if (Ta[A_INTR]) { ADD(sh->unsplit, 1); return both(n, 0); }
	}
	if (!adv) return both(n, 0);
	rs = (seed * 7919 + s) * 2654435761u | 1; rnd(); rnd();
	u32 top = mode == ONES ? 0 : (const u32[]){ 4, 32, 32, 300 }[rnd() >> 7 & 3];
	get(&T, Ta);
	u32 count[16] = { 0 };
	for (u32 at = Ta[A_CYC]; (int)(end - at) > 0; np++) {
		k = top ? 1 + (rnd() >> 5) % top : 1;
		if (k > end - at) k = end - at;
		if (!top) count[vmode(Ta)]++;
		if (!both(k, 0)) return 0;
		if (Ta[A_CYC] == at) break;
		at = Ta[A_CYC];
	}
	if (hash(Ta) != sh->tab[s].hash) {	/* an instruction that faulted before it was counted ended the slice */
		ADD(sh->extra, 1);
		if (!both(1, 0)) return 0;
		if (hash(Ta) != sh->tab[s].hash) {
			if (!sh->trouble++) printf("TROUBLE: slice %u cut into pieces does not end as the whole slice, on the TRUSTED core (mode %s)\n", (unsigned)s, mname[mode]);
			fflush(stdout); quit(0);
		}
	}
	if (!top) for (int i = 0; i < 16; i++) if (count[i]) ADD(sh->by_mode[i], count[i]);
	ADD(sh->pieces[mode], np);
	return 1;
}

/* ------------------------------------------------------------------ finding the first wrong instruction */
static int trial_status;
static int trial_piece_ok(int k)	/* both run k more, in a copy of this process: equal? */
{
	int st = 0, pid = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) {
		watchdog(3000); hooked = 0;
		T.step(T.cpu, k); cstep(k);
		quit(same() && ram_same() ? 0 : 1);
	}
	waitpid(pid, &st, 0);
	trial_status = st;
	return !st;
}
static u32 peek_phys(Core *c, u32 a) { u32 v = 0; if (a <= ram - 4) memcpy(&v, c->mem + a, 4); return v; }
static int peek(Core *c, const u32 *a, u32 la)	/* a byte at a linear address, without any trace; -1 not mapped */
{
	if (a[A_CR0] >> 31) {
		u32 d = peek_phys(c, (a[A_CR3] & ~4095u) + (la >> 22) * 4), t;
		if (!(d & 1)) return -1;
		t = peek_phys(c, (d & ~4095u) + (la >> 12 & 1023) * 4);
		if (!(t & 1)) return -1;
		la = (t & ~4095u) | (la & 4095);
	}
	return la < ram ? c->mem[la] : -1;
}
static int vmode(const u32 *a)	/* 0 real, 1 V86, 2-9: protected 16/32 bit code, by ring */
{
	if (!(a[A_CR0] & 1)) return 0;
	if (a[A_FL] >> 17 & 1) return 1;
	return 2 + (a[A_SEG + 4 + 3] >> 14 & 1) * 4 + (a[A_CPL] & 3);
}
static const char *vname(int m)
{
	static char b[40];
	if (m < 2) return m ? "virtual 8086" : "real mode";
	sprintf(b, "protected, %d-bit code, ring %d", (m - 2) / 4 ? 32 : 16, (m - 2) % 4);
	return b;
}
static void print_code(Core *c, const u32 *a)
{
	u32 la = a[A_SEG + 5] + a[A_EIP];
	out("%04x:%08x  bytes", a[A_SEG + 4], a[A_EIP]);
	for (int i = 0; i < 15; i++) {
		int b = peek(c, a, la + i);
		if (!(la + i & 4095) && i) out(" |");
		if (b < 0) { out(" ??"); break; }
		out(" %02x", b);
	}
	out("   (linear %08x%s)\n", la, (la & 4095) > 4080 ? ", at a page end" : "");
}
static void print_state(const char *t, const u32 *a, const u32 *o)	/* fields that differ from o are marked */
{
	static const char *const g[8] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" }, *const sn[8] = { "es", "cs", "ss", "ds", "fs", "gs", "ldt", "tr" };
#define M(i) (o && a[i] != o[i] ? '*' : ' ')
	out("  %s\n   ", t);
	for (int i = 0; i < 8; i++) out("%c%s=%08x", M(i), g[i], a[i]);
	u32 f = a[A_FL];
	out("\n   %ceip=%08x%ceflags=%08x [", M(A_EIP), a[A_EIP], M(A_FL), f);
	static const struct { u32 m; const char *n; } fb[] = { { 1, "CF" }, { 4, "PF" }, { 16, "AF" }, { 64, "ZF" }, { 128, "SF" }, { 0x800, "OF" }, { 0x400, "DF" }, { 0x200, "IF" }, { 0x100, "TF" }, { 0x4000, "NT" }, { 0x10000, "RF" }, { 0x20000, "VM" } };
	for (u32 i = 0; i < sizeof fb / sizeof *fb; i++) {
		int d = o && (f ^ o[A_FL]) & fb[i].m;
		if (f & fb[i].m || d) out("%s%s%s", d ? " *" : " ", f & fb[i].m ? "" : "no ", fb[i].n);
	}
	out(" ]%ccpl=%u%chalt=%u%cintr=%u%ccount=%u\n   ", M(A_CPL), a[A_CPL], M(A_HALT), a[A_HALT], M(A_INTR), a[A_INTR], M(A_CYC), a[A_CYC]);
	for (int i = 0; i < 8; i++) {
		const u32 *s = a + A_SEG + i * 4;
		char m = ' ';
		for (int k = 0; k < 4; k++) if (M(A_SEG + i * 4 + k) == '*') m = '*';
		out("%c%s=%04x (%08x+%x, %04x)%s", m, sn[i], s[0], s[1], a[A_LIMIT + i], s[3], i == 3 ? "\n   " : "");
	}
	out("\n   %ccr0=%08x%ccr2=%08x%ccr3=%08x%cgdt=%08x%c/%x%cidt=%08x%c/%x%clast exception=%d%cerror code=%x", M(A_CR0), a[A_CR0], M(A_CR2), a[A_CR2], M(A_CR3), a[A_CR3],
	    M(A_GDTB), a[A_GDTB], M(A_GDTL), a[A_GDTL], M(A_IDTB), a[A_IDTB], M(A_IDTL), a[A_IDTL], M(A_EXC), a[A_EXC], M(A_ERR), a[A_ERR]);
	for (int i = 0; i < 8; i++) if (a[A_DR + i] || M(A_DR + i) == '*') out("%cdr%d=%08x", M(A_DR + i), i, a[A_DR + i]);
	if (o && M(A_STREAM) == '*') out("\n   *device answers used: %u", a[A_STREAM] & 0x7fffffff);
	if (o && M(A_IO) == '*') out("\n   *other device accesses");
	if (a[A_SAVED]) {
		out("\n   *host registers not given back:");
		for (int i = 4; i < 13; i++) if (a[A_SAVED] >> i & 1) out(i == 12 ? " sp" : " r%d", i);
	}
	out("\n");
}
static void print_events(const char *t, Core *c, u32 from)
{
	if (c->nio == from) return;
	out("  last device accesses of %s since the slice began:", t);
	u32 i = c->nio - from > 8 ? c->nio - 8 : from;
	if (i != from) out(" ... ");
	for (; i != c->nio; i++) {
		Ev *e = &c->log[i & 15];
		if (e->kind == 128) out(" [interrupt %02x]", e->v);
		else out(" %s%s%s%d %x=%x;", e->kind & 32 ? "mem " : "", e->kind & 64 ? "string " : "", e->kind & 16 ? "write" : "read", (e->kind & 15) * 8, e->a, e->v);
	}
	out("\n");
}
struct info { int signo, err, code; u32 addr; };
static void onsig(int s, struct info *si, u32 *uc)	/* only in the last copy, which is there to be asked how the candidate died */
{
	out("  THE CANDIDATE DIED: %s", s == SIGSEGV ? "access to an unmapped address (SIGSEGV)" : s == SIGBUS ? "unaligned LDRD/STRD/LDM/STM or the like (SIGBUS; a fault on the M33 too)" :
	    s == SIGILL ? "undefined instruction (SIGILL)" : s == SIGALRM ? "endless loop" : s == SIGABRT ? "abort()" : "signal");
	if (s != SIGALRM && s != SIGABRT) out(", address %08x", si->addr);
	out("\n  host pc=%08x lr=%08x sp=%08x\n  host registers", uc[23], uc[22], uc[21]);
	for (int i = 0; i < 13; i++) out(" r%d=%08x", i, uc[8 + i]);
	out("\n");
	quit(0);
}
static void catch_signals(void)
{
	static char stk[32768] __attribute__((aligned(8)));
	lx_stack_t ss = { stk, 0, sizeof stk };
	lx_sigaltstack(&ss, 0);
	struct lx_sigaction a = { (void (*)(int))onsig, SA_ONSTACK | 4 /* SA_SIGINFO */ };
	static const u8 sg[] = { SIGSEGV, SIGBUS, SIGILL, SIGABRT, SIGALRM, SIGTRAP, SIGFPE };
	for (u32 i = 0; i < sizeof sg; i++) lx_sigaction(sg[i], &a, 0);
}
static u8 *was;
static int in_copy(void) { int st, pid = sys(SYS_fork, 0, 0, 0, 0, 0, 0); if (pid) waitpid(pid, &st, 0); return !pid; }
static u32 rslice;

static void narrow(int k) __attribute__((noreturn));
static void narrow(int k)		/* the next piece of k instructions goes wrong */
{
	int j;
	hooked = 0;
	for (j = 0; j < k && trial_piece_ok(j); j++) ;
	if (j == k) trial_piece_ok(k);
	int died = trial_status & 0x7f;
	was = mmap(0, ram, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	get(&T, Ta);
	u32 at = Ta[A_CYC];
	out("FIRST DIFFERENCE, %s, mode \"%s\": instruction %u", fname, mname[rmode], at + j);
	out(" (recorded slice %u, a cpui386_step(%d) starting at instruction %u; the first %d of it are equal%s)\n", rslice, k, at, j ? j - 1 : 0, j == k && k > 1 ? "; only the last one, at the end of the slice, shows it" : "");
	if (!j) out("  It is not an instruction: cpui386_step(0), which only takes a pending interrupt, differs.\n");
	if (in_copy()) {
		if (j > 1) { T.step(T.cpu, j - 1); get(&T, Ta); }
		memcpy(was, T.mem, ram);
		if (j) { out("  %s: ", vname(vmode(Ta))); print_code(&T, Ta); }
		print_state("before (both)", Ta, 0);
		quit(0);
	}
	if (in_copy()) {
		u32 e0 = T.nio, e1 = C.nio;
		T.step(T.cpu, j);
		get(&T, Ta);
		if (died) { print_state("after, trusted", Ta, 0); print_events("the trusted core", &T, e0); catch_signals(); watchdog(3000); }
		cstep(j);
		watchdog(0);
		get(&C, Ca);
		if (died) out("  (this time the candidate came back)\n");
		print_state("after, trusted", Ta, Ca);
		print_state("after, candidate (* = differs)", Ca, Ta);
		print_events("the trusted core", &T, e0);
		print_events("the candidate", &C, e1);
		int n = 0;
		u32 total = 0;
		for (u32 i = 0; i < ram; i++) if (T.mem[i] != C.mem[i]) {
			total++;
			if (n++ < 16) out("%s %06x: %02x -> %02x, candidate %02x\n", n == 1 ? "  RAM (physical address: before -> trusted, candidate)\n   " : "   ", i, was[i], T.mem[i], C.mem[i]);
		}
		out(total ? "  %u bytes of RAM differ\n" : "  RAM is equal\n", total);
		quit(0);
	}
	if (k > 1) {
		u32 i;			/* (STI and the like take the next instruction with them, and a halted CPU does not count) */
		int n = 0, bad = 0;
		while (i = T.cyc(T.cpu) - at, i <= (u32)j && n++ < 2 * j + 4 && !(bad = !trial_piece_ok(1))) { T.step(T.cpu, 1); cstep(1); }
		if (!bad) out("  Run one at a time from the start of the slice, these %d instructions give no difference: it takes an instruction before or after in the same slice.\n", j + 1);
		else out("  Run one at a time, instruction %u is the first to differ%s.\n", at + i + 1, i + 1 == (u32)j ? " too" : i + 1 < (u32)j ? " (EARLIER: later ones hid it)" : "");
	}
	quit(0);
}
static void hook(int k) { if (!trial_piece_ok(k)) narrow(k); }

static void refine(int mode, u32 b0, u32 b1) __attribute__((noreturn));
static void refine(int mode, u32 b0, u32 b1)	/* in the copy made before the block: one of its slices goes wrong */
{
	if (mode == WHOLE) sh->dead = 1;
	if (__atomic_exchange_n(&sh->failed[mode], 1, __ATOMIC_ACQ_REL)) quit(0);	/* one report a mode */
	rmode = mode;
	for (u32 s = b0; s < b1; s++) {
		int st = 0, pid = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
		if (!pid) { watchdog(5000); quit(do_slice(mode, s) && ram_same() ? 0 : 1); }
		waitpid(pid, &st, 0);
		if (st) { rslice = s; hooked = 1; do_slice(mode, s); break; }
		do_slice(mode, s);
	}
	out("A difference in the slices %u to %u was seen once, but not again when looked for: does the candidate depend on something outside its state?\n", b0, b1);
	quit(0);
}

/* ------------------------------------------------------------------ the run */
static u32 blockn[NMODES] = { 512, 64, 256 };
static void run_segment(int mode, u32 s0, u32 s1)
{
	for (u32 b0 = s0, b1; b0 < s1; b0 = b1) {
		int fd[2];
		char x;
		b1 = b0 + blockn[mode] < s1 ? b0 + blockn[mode] : s1;
		if (mode != WHOLE && sh->failed[mode]) return;
		sys(SYS_pipe, (long)fd, 0, 0, 0, 0, 0);
		int pid = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
		if (!pid) {
			sys(SYS_close, fd[1], 0, 0, 0, 0, 0);
			sys(SYS_read, fd[0], (long)&x, 1, 0, 0, 0);	/* returns when the other end is closed: the runner gave up or died */
			refine(mode, b0, b1);
		}
		sys(SYS_close, fd[0], 0, 0, 0, 0, 0);
		watchdog(15000);
		u32 c0 = T.cyc(T.cpu);
		for (u32 s = b0; s < b1; s++) if (!do_slice(mode, s)) quit(1);
		if (!ram_same()) quit(1);
		watchdog(0);
		ADD(sh->instr[mode], T.cyc(T.cpu) - c0);
		ADD(sh->nslice[mode], b1 - b0);
		sys(SYS_kill, pid, 9, 0, 0, 0, 0);
		sys(SYS_wait4, pid, 0, 0, 0, 0, 0);
		sys(SYS_close, fd[1], 0, 0, 0, 0, 0);
	}
}
static int jobs = 3, active, slot_pid[16];
static int spawn(void)		/* fork with at most `jobs' children; in the child: its slot number + 1 */
{
	int st, i;
	if (active >= jobs) { int p = waitpid(-1, &st, 0); for (i = 0; i < jobs; i++) if (slot_pid[i] == p) { slot_pid[i] = 0; active--; } }
	for (i = 0; i < jobs && slot_pid[i]; i++) ;
	int pid = sys(SYS_fork, 0, 0, 0, 0, 0, 0);
	if (!pid) return i + 1;
	slot_pid[i] = pid; active++;
	return 0;
}
static u32 every[NMODES], seg = 1024;
static void runner(void)
{
	for (u32 s = 0, i = 0; s < slices; s += seg, i++) {
		u32 e = s + seg < slices ? s + seg : slices;
		for (int m = ONES; m <= SPLIT; m++)
			if (every[m] && i % every[m] == (m == ONES ? 0 : every[m] / 2) && !sh->failed[m] && spawn()) { run_segment(m, s, e); quit(0); }
		run_segment(WHOLE, s, e);
	}
	sh->used_up = next(&T) == 0xffffffffu;
	quit(0);
}

/* ------------------------------------------------------------------ cost */
/* Both cores are the same build here. From one state, B runs two instructions and A runs one: the difference in host instructions is the
 * cost of the second instruction inside a running slice. Then A runs it too and they are equal again. */
#define KEYS (1 << 18)
typedef struct { u32 n; uint64_t sum; } Cost;
static Cost *cost;
static int cfd;
static u32 rdc(void) { uint64_t b[3] = { 0, 0, 0 }; sys(SYS_read, cfd, (long)b, sizeof b, 0, 0, 0); return b[1]; }
/* key: opcode 0-7 | 0F 8 | memory operand 9 | 32-bit operand 10 | reg field of groups 11-13 | REP 14 | other prefix 15 |
 * starts in the last 15 bytes of a page 16 (the core works out its length there) |
 * the instruction before it was in another page or segment 17: it carries the cost of arriving there */
static u32 classify(Core *c, const u32 *a)
{
	u32 la = a[A_SEG + 5] + a[A_EIP], o32 = a[A_SEG + 7] >> 14 & 1, k = 0, pre = 0, rep = 0;
	int i = 0, b;
	for (;; i++) {
		b = peek(c, a, la + i);
		if (b < 0 || i > 14) return KEYS - 1;
		if (b == 0x66) { o32 ^= 1; continue; }
		if (b == 0xf2 || b == 0xf3) { rep = 1; continue; }
		if (b == 0x67 || b == 0xf0 || (b & 0xe7) == 0x26 || b == 0x64 || b == 0x65) { pre = 1; continue; }
		break;
	}
	int m = 0, two = b == 0x0f;
	if (two) { b = peek(c, a, la + ++i); if (b < 0) return KEYS - 1; }
	if (two) m = !((b >= 0x80 && b < 0x90) || (b >= 0xa0 && b < 0xa3) || (b >= 0xa8 && b < 0xab) || (b >= 0xc8 && b < 0xd0) || (b >= 4 && b < 0x10));
	else m = (b < 0x40 && (b & 7) < 4) || (b >= 0x62 && b <= 0x63) || b == 0x69 || b == 0x6b || (b >= 0x80 && b < 0x90) || b == 0xc0 || b == 0xc1 || (b >= 0xc4 && b <= 0xc7) ||
		(b >= 0xd0 && b <= 0xd3) || (b >= 0xd8 && b < 0xe0) || b == 0xf6 || b == 0xf7 || b >= 0xfe;
	k = b | two << 8 | o32 << 10 | rep << 14 | pre << 15 | ((la & 4095) > 4080) << 16;
	if (m) {
		int r = peek(c, a, la + i + 1);
		if (r < 0) return KEYS - 1;
		if (r < 0xc0) k |= 1 << 9;
		if (two ? b < 2 || b == 0xba : (b >= 0x80 && b <= 0x83) || b == 0xc0 || b == 0xc1 || (b >= 0xd0 && b <= 0xd3) || b == 0xf6 || b == 0xf7 || b >= 0xfe) k |= (r >> 3 & 7) << 11;
	}
	return k;
}
static void cost_slice(u32 s, Cost *t)
{
	Core *A = &T, *B = &C;
	next(A); next(B);
	while (sh->done <= s) nap(100);
	u32 end = A->cyc(A->cpu) + sh->tab[s].adv, x, ha, hb, cy, from, sel;
	cfd = counter_open(1, -1);
	rdc();
	rs = s * 2654435761u | 1; rnd();
	while (cy = A->cyc(A->cpu), (int)(end - cy) >= 2) {
		if (!(rnd() >> 9 & 7)) { A->step(A->cpu, 1); B->step(B->cpu, 1); continue; }	/* or a loop of even length would show only half of its instructions */
		get(A, Ta); from = Ta[A_SEG + 5] + Ta[A_EIP]; sel = Ta[A_SEG + 4];
		x = rdc(); B->step(B->cpu, 2); hb = rdc() - x;
		x = rdc(); A->step(A->cpu, 1); ha = rdc() - x;
		get(A, Ta);
		if (Ta[A_CYC] == cy + 1 && B->cyc(B->cpu) == cy + 2) {
			u32 k = classify(A, Ta);
			if (k != KEYS - 1 && ((from ^ (Ta[A_SEG + 5] + Ta[A_EIP])) >> 12 || sel != Ta[A_SEG + 4])) k |= 1 << 17;
			Cost *q = &t[k];
			A->step(A->cpu, 1);
			q->n++; q->sum += (int)(hb - ha);
			t[KEYS].n++; t[KEYS].sum += ha;
		} else while ((int)(B->cyc(B->cpu) - A->cyc(A->cpu)) > 0) A->step(A->cpu, B->cyc(B->cpu) - A->cyc(A->cpu));
		if (!same()) { ADD(sh->trouble, 1); break; }	/* cannot stay in step: give this slice up */
		if (Ta[A_CYC] == cy) break;
	}
	quit(0);
}
static void cost_runner(u32 nth)
{
	for (u32 s = 0; s < slices; s++) {
		if (s % nth == nth / 2 && !(*T.p >> 31)) { int k = spawn(); if (k) cost_slice(s, cost + (k - 1) * (KEYS + 1)); }
		u32 w = next(&T);
		next(&C);
		if (w >> 31) { T.raise(T.cpu); C.raise(C.cpu); }
		u32 c0 = T.cyc(T.cpu);
		T.step(T.cpu, w & 0x7fffffff);
		sh->tab[s].adv = T.cyc(T.cpu) - c0;
		__atomic_store_n(&sh->done, s + 1, __ATOMIC_RELEASE);
		C.step(C.cpu, w & 0x7fffffff);
	}
	quit(0);
}
static void alone(Core *c)
{
	uint64_t a[3], b[3], m[3] = { 0, 0, 0 };
	int fd = counter_open(1, -1);
	counter_open(0, fd);
	sys(SYS_read, fd, (long)a, sizeof a, 0, 0, 0);
	for (u32 s = 0; s < slices; s++) {
		if (!m[0] && c->cyc(c->cpu) >= 60000000) { sys(SYS_read, fd, (long)m, sizeof m, 0, 0, 0); m[0] = c->cyc(c->cpu); }
		u32 w = next(c);
		if (w >> 31) c->raise(c->cpu);
		c->step(c->cpu, w & 0x7fffffff);
	}
	sys(SYS_read, fd, (long)b, sizeof b, 0, 0, 0);
	u32 n = c->cyc(c->cpu), h = 2166136261u;
	get(c, Ta);
	for (int i = 0; i < 10; i++) h = (h ^ Ta[i]) * 16777619u;	/* the hash of ../cpu/replay.c */
	for (u32 i = 0; i < ram / 4; i++) h = (h ^ ((u32 *)c->mem)[i]) * 16777619u;
	double x = (double)(b[1] - a[1]) / n, y = m[0] ? (double)(b[1] - m[1]) / (n - (u32)m[0]) : 0;
	printf("%.3f %.3f %u %08x %s Pi cycles %.1f\n", x, y, (unsigned)n, (unsigned)h, next(c) == 0xffffffffu ? "complete" : "OUT-OF-STEP", (double)(b[2] - a[2]) / n);
}

int main(int argc, char **argv)
{
	int i, limit = 0, costof = 0, solo = 0, nth = 32, fast = 0;
	for (i = 1; i < argc && argv[i][0] == '-'; i += 2) {
		const char *v = i + 1 < argc ? argv[i + 1] : "";
		switch (argv[i][1]) {
		case 'o': every[ONES] = atoi(v); break;
		case 's': every[SPLIT] = atoi(v); break;
		case 'g': seg = atoi(v); break;
		case 'j': jobs = atoi(v); if (jobs > 16) jobs = 16; if (jobs < 1) jobs = 1; break;
		case 'S': seed = atoi(v); break;
		case 'x': limit = atoi(v); break;	/* only the first so many slices */
		case 'c': costof = *v; break;
		case 'p': solo = *v; break;
		case 'n': nth = atoi(v); break;
		default: printf("option %s?\n", argv[i]); return 2;
		}
	}
	(void)fast;
	if (i >= argc) return 2;
	fname = strrchr(argv[i], '/') ? strrchr(argv[i], '/') + 1 : argv[i];
	int fd = sys(SYS_open, (long)argv[i], 0, 0, 0, 0, 0);
	if (fd < 0) { printf("cannot open %s\n", argv[i]); return 2; }
	u32 len = sys(SYS_lseek, fd, 0, 2, 0, 0, 0);
	const u32 *f = mmap(0, len, PROT_READ, MAP_PRIVATE, fd, 0);
	ram = f[1]; slices = f[2];
	stream = f + 3 + ram / 4; stream_end = f + len / 4;
	if (f[0] != 0x36383352 || !slices || (ram & 15)) { printf("%s is not a complete recording\n", argv[i]); return 2; }
	if (limit && slices > (u32)limit) slices = limit;
	sh = mmap(0, sizeof *sh + slices * sizeof(Tab), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (solo) { Core *c = solo == 'C' ? &C : &T; setup(c, solo == 'C', f + 3); alone(c); return 0; }
	setup(&T, costof == 'C', f + 3);
	setup(&C, costof != 'T', f + 3);
	if (every[ONES] && every[SPLIT] && jobs < 2) jobs = 2;	/* the first child of a segment waits for the table, so a second place must be free */
	if (costof) {
		cost = mmap(0, jobs * (KEYS + 1) * sizeof(Cost), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	}
	int life[2];			/* the write end is open in every process of the run: end of file = all are gone */
	char x;
	double t0 = seconds();
	sys(SYS_pipe, (long)life, 0, 0, 0, 0, 0);
	if (!sys(SYS_fork, 0, 0, 0, 0, 0, 0)) {
		sys(SYS_close, life[0], 0, 0, 0, 0, 0);
		if (costof) cost_runner(nth); else runner();
	}
	sys(SYS_close, life[1], 0, 0, 0, 0, 0);
	sys(SYS_read, life[0], (long)&x, 1, 0, 0, 0);
	if (costof) {
		Cost all = { 0, 0 };
		for (int k = 0; k <= KEYS; k++) {
			Cost q = { 0, 0 };
			for (int j = 0; j < jobs; j++) { q.n += cost[j * (KEYS + 1) + k].n; q.sum += cost[j * (KEYS + 1) + k].sum; }
			if (q.n && k < KEYS) printf("%d %u %.0f\n", k, (unsigned)q.n, (double)(int64_t)q.sum);
			else if (k == KEYS) printf("# %u samples, %.1f host instructions for a slice of one, %u slices given up, %.1f s\n", (unsigned)q.n, q.n ? (double)q.sum / q.n : 0, (unsigned)sh->trouble, seconds() - t0);
		}
		return 0;
	}
	int bad = 0;
	for (int m = 0; m < NMODES; m++) {
		if (m && !every[m]) continue;
		int f = sh->failed[m] || (!m && sh->nslice[0] != slices);
		bad |= f;
		printf("%s  %-8.*s %-13s %10.3f M instructions in %u slices", f ? "FAIL" : m && sh->failed[WHOLE] ? "cut " : "PASS", (int)strcspn(fname, "."), fname, mname[m], sh->instr[m] / 1e6, (unsigned)sh->nslice[m]);
		if (m) printf(", %.1f M steps", sh->pieces[m] / 1e6);
		else printf(" of %u%s", (unsigned)slices, sh->used_up ? ", recording used up exactly" : limit ? "" : f ? "" : ", RECORDING NOT USED UP");
		printf("\n");
	}
	if (!limit && !sh->used_up) bad = 1;
	if (sh->trouble) { bad = 1; printf("FAIL  the pieces are not neutral on the trusted core (see TROUBLE)\n"); }
	if (every[ONES]) {
		u32 t = 0;
		for (int k = 0; k < 16; k++) t += sh->by_mode[k];
		printf("      covered one by one:");
		for (int k = 0; k < 10; k++) if (sh->by_mode[k]) printf(" %s %.3f M;", vname(k), sh->by_mode[k] / 1e6);
		printf(" (%u slices with a waiting interrupt run whole, %u ended by an uncounted fault)\n", (unsigned)sh->unsplit, (unsigned)sh->extra);
	}
	printf("      %.1f s\n", seconds() - t0);
	for (int m = 0; m < NMODES; m++) if (sh->failed[m]) printf("%.*s", (int)sh->replen[m], sh->rep[m]);
	return bad;
}
