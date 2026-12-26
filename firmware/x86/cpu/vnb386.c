/* vnb386: an Intel 80386 interpreter for a small, slow-memory host (RP2350B: Cortex-M33, guest RAM in PSRAM).
 * Original code of the vintage notebook project. The design is described in README.md; the behaviour that has to match
 * the reference machine is stated in ../cosim/CONTRACT.md.
 *
 * Order of this file: flags, faults, memory (TLB), segments, control transfers and interrupts, task switch, operand
 * access, arithmetic, string instructions, instruction bytes, the interpreter loop (ops.inc), the public functions. */
#include "vnb386.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ flags
 * The six arithmetic flags are not kept as bits. Every flag-setting operation leaves two words:
 *   res   its result, sign-extended to 32 bits
 *   aux   bit 31 = CF, bit 30 = CF ^ OF, bit 4 = AF, bit 1 = flips SF, bit 0 = flips PF; other bits are junk
 * so ZF = (res == 0), SF = sign of res (^ aux.1), PF = parity of res (^ aux.0), and no reader needs to know which
 * operation it was. aux.1 and aux.0 are only ever set when flags are loaded as a whole (POPF, SAHF, IRET). */
#define ZF_()	(cpu->res == 0)
#define CF_()	(cpu->aux >> 31)
#define OF_()	((cpu->aux ^ (cpu->aux << 1)) >> 31)
#define SF_()	((cpu->res ^ (cpu->aux << 30)) >> 31)
#define LT_()	((cpu->res ^ (cpu->aux << 30) ^ cpu->aux ^ (cpu->aux << 1)) >> 31)	/* SF != OF */
INLINE u32 PF_(CPUI386 *cpu)
{
	u32 p = cpu->res & 0xff;
	p ^= p >> 4;
	return ((0x9669u >> (p & 15)) ^ cpu->aux) & 1;
}

NOINL u32 get_arith(CPUI386 *cpu)
{
	return CF_() | PF_(cpu) << 2 | (cpu->aux & F_AF) | (u32)ZF_() << 6 | SF_() << 7 | OF_() << 11;
}
NOINL void set_arith(CPUI386 *cpu, u32 f)
{
	u32 cf = f & 1, of = (f >> 11) & 1;
	cpu->res = (f & F_ZF) ? 0 : 1;	/* parity of 0 is even (1), of 1 odd (0) */
	cpu->aux = cf << 31 | (cf ^ of) << 30 | (f & F_AF) | ((f >> 7) & 1) << 1 |
		   (((f >> 2) & 1) ^ ((f >> 6) & 1));
}
INLINE u32 get_flags(CPUI386 *cpu) { return cpu->fl | get_arith(cpu); }
static void set_flags(CPUI386 *cpu, u32 f)
{
	f = (f & cpu->flmask) | 2;
	cpu->fl = f & ~F_ARITH;
	set_arith(cpu, f);
}
INLINE void set_cf(CPUI386 *cpu, u32 c) { cpu->aux ^= (0u - (CF_() ^ c)) & 0xc0000000u; }	/* OF stays */
INLINE void set_cf_of(CPUI386 *cpu, u32 c, u32 o) { cpu->aux = (cpu->aux & 0x3fffffffu) | c << 31 | (c ^ o) << 30; }
static void set_zf(CPUI386 *cpu, u32 z) { set_arith(cpu, (get_arith(cpu) & ~F_ZF) | (z ? F_ZF : 0)); }
#define IOPL_() ((cpu->fl >> 12) & 3)
#define PM_()	((cpu->cr0 & CR0_PE) && !(cpu->fl & F_VM))

/* ----------------------------------------------------------------- faults
 * One setjmp per slice (cpui386_step). A fault anywhere below longjmps there; the guest state is still that of the
 * start of the instruction because handlers change registers only after their last access that can fault. */
COLD NORET void raise_(CPUI386 *cpu, int vec, u32 err)
{
	cpu->excno = vec;
	cpu->excerr = err;
	longjmp(*cpu->jb, 1);
}
#define GP0() raise_(cpu, X_GP, 0)
#define UD()  raise_(cpu, X_UD, 0)

/* ----------------------------------------------------------------- memory */
/* vnb386_direct(): a stretch of device addresses that is plain memory for now, somewhere else than in mem */
INLINE bool in_dir(CPUI386 *cpu, u32 pa) { return pa - cpu->dir_pa < cpu->dir_len; }
INLINE u8 *ram_at(CPUI386 *cpu, u32 pa) { return UNLIKELY(in_dir(cpu, pa)) ? cpu->dir_host + (pa - cpu->dir_pa) : cpu->mem + pa; }
/* vnb386_hole(): addresses with nothing behind them. Only the slow ways ask: tlb_fill marks such pages like a device's */
INLINE bool in_hole(CPUI386 *cpu, u32 pa) { return pa - cpu->hole_pa < cpu->hole_len; }
INLINE bool is_io(CPUI386 *cpu, u32 pa) { return (pa - 0xa0000u < 0x20000u || pa >= 0xe0000000u) && cpu->cb.iomem_read8 && !in_dir(cpu, pa); }

NOINL u32 phys_rd(CPUI386 *cpu, u32 pa, int n)
{
	if (is_io(cpu, pa)) {
		if (n == 1) return cpu->cb.iomem_read8(cpu->cb.iomem, pa);
		if (n == 2) return cpu->cb.iomem_read16(cpu->cb.iomem, pa);
		return cpu->cb.iomem_read32(cpu->cb.iomem, pa);
	}
	if (in_hole(cpu, pa)) return n == 1 ? 0xff : n == 2 ? 0xffff : 0xffffffffu;
	if (pa > cpu->mem_last || cpu->mem_last - pa < (u32)n - 1) return 0;
	const u8 *m = ram_at(cpu, pa);
	return n == 1 ? *m : n == 2 ? LD16(m) : LD32(m);
}
NOINL void phys_wr(CPUI386 *cpu, u32 pa, u32 v, int n)
{
	if (is_io(cpu, pa)) {
		if (n == 1) cpu->cb.iomem_write8(cpu->cb.iomem, pa, v);
		else if (n == 2) cpu->cb.iomem_write16(cpu->cb.iomem, pa, v);
		else cpu->cb.iomem_write32(cpu->cb.iomem, pa, v);
		return;
	}
	if (pa > cpu->mem_last || cpu->mem_last - pa < (u32)n - 1 || in_hole(cpu, pa)) return;
	u8 *m = ram_at(cpu, pa);
	if (n == 1) *m = v;
	else if (n == 2) ST16(m, v);
	else ST32(m, v);
}

static void dc_flush(CPUI386 *cpu)		/* after a change of GDTR, LDTR or the page tables */
{
	for (u32 m = cpu->dcmap; m; m &= m - 1) cpu->dc[__builtin_ctz(m)].sel = 0xffffffffu;
	cpu->dcmap = 0;
	cpu->dc0 = NULL;
}
_Static_assert(DC_N <= 32 && VNB386_TLB_BITS >= 4, "dcmap is one word, tlbmap whole ones");
#if VNB386_ASM
extern const u32 ea_p16[], ea_p32[], ea_r16[];
static void ea_mode(CPUI386 *cpu)		/* CR0.PE or PG may have changed: which address routines fast.S uses */
{
	cpu->ea16 = cpu->cr0 & (CR0_PE | CR0_PG) ? ea_p16 : ea_r16;
	cpu->ea32 = ea_p32;
	cpu->ea_tab = cpu->dasz ? cpu->ea32 : cpu->ea16;
	cpu->ea_tabw = (const u32 *)cpu->ea_tab + 192;
}
#else
#define ea_mode(cpu) ((void)0)
#endif
static void tlb_flush(CPUI386 *cpu)
{
	ea_mode(cpu);
	dc_flush(cpu);
	STK_DROP(cpu);
	/* Windows reloads CR3 thousands of times a second and uses few pages in between: only what was filled is emptied */
	for (unsigned w = 0; w < 2 * TLB_N / 32; w++) {
		u32 m = cpu->tlbmap[w];
		if (!m) continue;
		cpu->tlbmap[w] = 0;
		Tlb *t = w < TLB_N / 32 ? &cpu->tlbs[w * 32] : &cpu->tlbu[w * 32 - TLB_N];
		for (; m; m &= m - 1) { Tlb *e = &t[__builtin_ctz(m)]; e->rtag = e->wtag = TAG_NONE; }
	}
	if (UNLIKELY(!(cpu->l2gen += 2))) { memset(cpu->l2, 0, sizeof cpu->l2); cpu->l2gen = 2; }
	cpu->l2key = cpu->l2gen | (cpu->tlb == cpu->tlbu);
	const u32 pd = PAGE(cpu->cr3);
	cpu->pd = (cpu->cr0 & CR0_PG) && pd < cpu->ram_end && pd - 0xa0000u >= 0x20000u ? cpu->mem + pd : NULL;
	cpu->cp_la = 1;
	cpu->lim = NULL;
}

INLINE u32 tab_rd(CPUI386 *cpu, u32 pa)	/* a page table entry, usually in low or extended memory */
{
	return LIKELY(pa - 0xa0000u >= 0x20000u && pa < cpu->mem_last) ? *(u32 *)(cpu->mem + pa) : phys_rd(cpu, pa, 4);
}
/* Translate la for table t (which says supervisor or user), raise #PF if it is not allowed, and fill the entry.
 * The write tag is given by a write, or when the page's dirty bit is set already (and it may be written): so the dirty bit is set
 * exactly when the page is first written.
 * The stack shortcut (stk_*) stays: a page that only leaves the TLB is still where it was. */
INLINE Tlb *tlb_fill_(CPUI386 *cpu, Tlb *t, u32 la, int wr, int may_raise)
{
	const u32 pn = PN(la), ix = pn & (TLB_N - 1), user = t == cpu->tlbu, key = cpu->l2gen | user;
	Tlb *e = &t[ix];
	L2e *h = &cpu->l2[L2I(pn)], f = *h;
	const Tlb o = *e;
	if (f.key == key && f.rtag == pn && !(wr && f.wtag != pn)) {
		if (!(o.rtag & TAG_SLOW)) { L2e *v = &cpu->l2[L2I(o.rtag)]; v->rtag = o.rtag; v->wtag = o.wtag; v->add = o.add; v->key = key; }
		e->rtag = f.rtag; e->wtag = f.wtag; e->add = f.add;
		cpu->tlbmap[(ix + user * TLB_N) >> 5] |= 1u << (ix & 31);
		return e;
	}
	u32 pa = PAGE(la);
	int w = 1;
	if (cpu->cr0 & CR0_PG) {
		u32 err = (wr ? 2 : 0) | (user ? 4 : 0);
		u32 pdp = PAGE(cpu->cr3) + (la >> 22) * 4, pde = tab_rd(cpu, pdp);
		if (!(pde & 1)) goto fault;
		if (!(pde & 0x20)) phys_wr(cpu, pdp, pde | 0x20, 4);
		u32 ptp = PAGE(pde) + ((la >> 12) & 1023) * 4, pte = tab_rd(cpu, ptp);
		if (!(pte & 1)) goto fault;
		u32 both = pde & pte;
		int deny = user ? !(both & 4) || (wr && !(both & 2)) : wr && !(both & 2) && (cpu->cr0 & CR0_WP);
		u32 npte = pte | 0x20 | (wr && !deny ? 0x40 : 0);
		if (npte != pte) phys_wr(cpu, ptp, npte, 4);
		if (deny) {
			err |= 1;
fault:
			if (!may_raise) return NULL;
			e->rtag = e->wtag = TAG_NONE;
			STK_DROP(cpu);
			cpu->cr2 = la;
			raise_(cpu, X_PF, err);
		}
		pa = PAGE(pte);
		w = wr || ((pte & 0x40) && ((both & 2) || (!user && !(cpu->cr0 & CR0_WP))));
	}
	if (f.key == key && f.rtag == pn) h->key = 0;	/* the walk's result replaces it */
	if (o.rtag != pn && !(o.rtag & TAG_SLOW)) { L2e *v = &cpu->l2[L2I(o.rtag)]; v->rtag = o.rtag; v->wtag = o.wtag; v->add = o.add; v->key = key; }
	u32 slow = is_io(cpu, pa) || in_hole(cpu, pa) || pa > cpu->mem_last || cpu->mem_last - pa < 4095 ? TAG_SLOW : 0;
	e->rtag = pn | slow;
	e->wtag = w ? pn | slow : TAG_NONE;
	e->add = slow ? (uintptr_t)(u32)(pa - PAGE(la)) : (uintptr_t)ram_at(cpu, pa) - PAGE(la);
	cpu->tlbmap[(ix + user * TLB_N) >> 5] |= 1u << (ix & 31);
	return e;
}
NOINL VNB386_HOT Tlb *tlb_fill(CPUI386 *cpu, Tlb *t, u32 la, int wr) { return tlb_fill_(cpu, t, la, wr, 1); }
/* The same without a fault: NULL if there would be one, or if the page is not plain RAM. For the short ways of far transfers and
 * interrupts: this access must be the next one that the full way makes too, because of the accessed and dirty bits. */
NOINL VNB386_HOT Tlb *tlb_try(CPUI386 *cpu, Tlb *t, u32 la, int wr)
{
	Tlb *e = tlb_fill_(cpu, t, la, wr, 0);
	return e && !(e->rtag & TAG_SLOW) ? e : NULL;
}
#if VNB386_ASM
/* fast.S met a page that is not in the TLB. Not 0: it is there now, as plain RAM: the instruction can start again from its first
 * byte. 0: the C loop has to look. */
VNB386_HOT int vnb386_h_miss(CPUI386 *cpu, u32 la, u32 wr) { return tlb_try(cpu, cpu->tlb, la, wr) != NULL; }
#endif
INLINE Tlb *tlb_get(CPUI386 *cpu, Tlb *t, u32 la, int wr)
{
	Tlb *e = &t[(la >> 12) & (TLB_N - 1)];
	if (((wr ? e->wtag : e->rtag) & ~TAG_SLOW) != PN(la)) e = tlb_fill(cpu, t, la, wr);
	return e;
}
#define TLB_IO(e)	((e)->rtag & TAG_SLOW)
#define TLB_HOST(e, la)	((u8 *)((e)->add + (la)))
#define TLB_PA(e, la)	((u32)(e)->add + (la))
/* physical address behind an entry, also for RAM */
INLINE u32 tlb_phys(CPUI386 *cpu, Tlb *e, u32 la)
{
	if (TLB_IO(e)) return TLB_PA(e, la);
	u8 *h = TLB_HOST(e, la);
	return UNLIKELY((uintptr_t)(h - cpu->dir_host) < cpu->dir_len) ? cpu->dir_pa + (u32)(h - cpu->dir_host) : (u32)(h - cpu->mem);
}

NOINL u32 lin_rd_slow(CPUI386 *cpu, Tlb *t, u32 la, int n)
{
	Tlb *e = tlb_get(cpu, t, la, 0);
	u32 in = 4096 - (la & 4095);
	if (LIKELY((u32)n <= in)) {
		if (TLB_IO(e)) return phys_rd(cpu, TLB_PA(e, la), n);
		u8 *h = TLB_HOST(e, la);
		return n == 1 ? *h : n == 2 ? LD16(h) : LD32(h);
	}
	u32 p1 = tlb_phys(cpu, e, la), p2 = tlb_phys(cpu, tlb_get(cpu, t, la + in, 0), la + in), v = 0;
	if (is_io(cpu, p1)) return phys_rd(cpu, p1, n);	/* the device gets the access whole */
	if (p1 > cpu->mem_last) return 0;
	for (int i = 0; i < n; i++) v |= phys_rd(cpu, (u32)i < in ? p1 + i : p2 + (i - in), 1) << (8 * i);
	return v;
}
NOINL void lin_wr_slow(CPUI386 *cpu, Tlb *t, u32 la, u32 v, int n)
{
	Tlb *e = tlb_get(cpu, t, la, 1);
	u32 in = 4096 - (la & 4095);
	if (LIKELY((u32)n <= in)) {
		if (TLB_IO(e)) { phys_wr(cpu, TLB_PA(e, la), v, n); return; }
		u8 *h = TLB_HOST(e, la);
		if (n == 1) *h = v; else if (n == 2) ST16(h, v); else ST32(h, v);
		return;
	}
	u32 p1 = tlb_phys(cpu, e, la), p2 = tlb_phys(cpu, tlb_get(cpu, t, la + in, 1), la + in);
	if (is_io(cpu, p1)) { phys_wr(cpu, p1, v, n); return; }
	if (p1 > cpu->mem_last) return;
	for (int i = 0; i < n; i++) phys_wr(cpu, (u32)i < in ? p1 + i : p2 + (i - in), (v >> (8 * i)) & 0xff, 1);
}

static u32 lin_rd(CPUI386 *cpu, Tlb *t, u32 la, int n)
{
	Tlb *e = &t[(la >> 12) & (TLB_N - 1)];
	if (LIKELY(e->rtag == PN(la + (n - 1)))) {
		u8 *h = TLB_HOST(e, la);
		return n == 2 ? LD16(h) : n == 4 ? LD32(h) : *h;
	}
	return lin_rd_slow(cpu, t, la, n);
}
static void lin_wr(CPUI386 *cpu, Tlb *t, u32 la, u32 v, int n)
{
	Tlb *e = &t[(la >> 12) & (TLB_N - 1)];
	if (LIKELY(e->wtag == PN(la + (n - 1)))) {
		u8 *h = TLB_HOST(e, la);
		if (n == 2) ST16(h, v); else if (n == 4) ST32(h, v); else *h = v;
		return;
	}
	lin_wr_slow(cpu, t, la, v, n);
}

/* The full segment check, for accesses that fail the inline comparison with rtop / wtop */
NOINL void seg_check(CPUI386 *cpu, Seg *s, u32 off, int n, int wr)
{
	if (!(cpu->cr0 & CR0_PE) && !STRICT) return;
	if ((cpu->cr0 & CR0_PE) && !(cpu->fl & F_VM) && s->limit == 0 && !(s->sel & ~3u)) GP0();
	if (STRICT) {
		int bad = 0;
		u32 last = off + n - 1;
		if (PM_()) {
			if (s->attr & A_CODE) bad = wr || !(s->attr & A_RW);
			else bad = wr && !(s->attr & A_RW);
		}
		if (PM_() && (s->attr & (A_CODE | A_DOWN)) == A_DOWN)
			bad |= off <= s->limit || last < off || last > ((s->attr & A_BIG) ? 0xffffffffu : 0xffffu);
		else bad |= last > s->limit || last < off;
		if (bad) raise_(cpu, s == &cpu->seg[SS] ? X_SS : X_GP, 0);
	}
}
INLINE void seg_tops_pm(Seg *s)		/* protected mode, not STRICT: only a null segment is refused */
{
	s->rtop = s->wtop = s->limit == 0 && !(s->sel & ~3u) ? 0 : 0xffffffffu;
}
INLINE void seg_hb(CPUI386 *cpu, Seg *s) { s->hb = s->base < cpu->low_max ? cpu->mem + s->base : NULL; }
static void seg_tops(CPUI386 *cpu, Seg *s)
{
	seg_hb(cpu, s);
	u32 top = 0xffffffffu;
	int r = 1, w = 1;
	if (PM_()) {
		if (s->limit == 0 && !(s->sel & ~3u)) r = w = 0;
		else if (STRICT) {
			if (s->attr & A_CODE) { w = 0; r = (s->attr & A_RW) != 0; }
			else { w = (s->attr & A_RW) != 0; if (s->attr & A_DOWN) r = w = 0; }
		}
	}
	if (STRICT && s->limit != 0xffffffffu) top = s->limit + 1;
	s->rtop = r ? top : 0;
	s->wtop = w ? top : 0;
}

/* Accesses of the rare paths: everything checked, nothing inlined */
static u32 mem_rd(CPUI386 *cpu, Tlb *t, Seg *s, u32 off, int n)
{
	if (off + (n - 1) >= s->rtop) seg_check(cpu, s, off, n, 0);
	return lin_rd(cpu, t, s->base + off, n);
}
static void mem_wr(CPUI386 *cpu, Tlb *t, Seg *s, u32 off, u32 v, int n)
{
	if (off + (n - 1) >= s->wtop) seg_check(cpu, s, off, n, 1);
	lin_wr(cpu, t, s->base + off, v, n);
}
NOINL u32 rd_slow(CPUI386 *cpu, Seg *s, u32 off, int n) { return mem_rd(cpu, cpu->tlb, s, off, n); }
NOINL void wr_slow(CPUI386 *cpu, Seg *s, u32 off, u32 v, int n) { mem_wr(cpu, cpu->tlb, s, off, v, n); }

/* The fast path: limit, TLB tag, access. The tag is compared with the page of the LAST byte while the entry is chosen
 * by the first, so an access that crosses a page misses and needs no test of its own. */
#define FAST(s, off, n, topf, tagf)						\
	u32 la = (s)->base + (off);						\
	Tlb *e = &cpu->tlb[(la >> 12) & (TLB_N - 1)];				\
	if (LIKELY((off) + (n - 1) < (s)->topf && e->tagf == PN(la + (n - 1))))
INLINE u32 rd8(CPUI386 *cpu, Seg *s, u32 off)  { FAST(s, off, 1, rtop, rtag) return *TLB_HOST(e, la); return rd_slow(cpu, s, off, 1); }
INLINE u32 rd16(CPUI386 *cpu, Seg *s, u32 off) { FAST(s, off, 2, rtop, rtag) return LD16(TLB_HOST(e, la)); return rd_slow(cpu, s, off, 2); }
INLINE u32 rd32(CPUI386 *cpu, Seg *s, u32 off) { FAST(s, off, 4, rtop, rtag) return LD32(TLB_HOST(e, la)); return rd_slow(cpu, s, off, 4); }
INLINE void wr16(CPUI386 *cpu, Seg *s, u32 off, u32 v) { FAST(s, off, 2, wtop, wtag) { ST16(TLB_HOST(e, la), v); return; } wr_slow(cpu, s, off, v, 2); }
INLINE void wr32(CPUI386 *cpu, Seg *s, u32 off, u32 v) { FAST(s, off, 4, wtop, wtag) { ST32(TLB_HOST(e, la), v); return; } wr_slow(cpu, s, off, v, 4); }

/* Writes and read-modify-writes go through a pointer: into RAM directly when possible, else to rmw.val, which
 * COMMIT() then delivers. All permission checks are done here, so nothing after it can fault. */
NOINL void *rw_slow(CPUI386 *cpu, Seg *s, u32 off, int n, int read)
{
	if (off + (n - 1) >= s->wtop) seg_check(cpu, s, off, n, 1);
	u32 la = s->base + off, in = 4096 - (la & 4095), v = 0;
	Tlb *e = tlb_get(cpu, cpu->tlb, la, 1);
	if ((u32)n <= in) {
		if (!TLB_IO(e)) return TLB_HOST(e, la);
		cpu->rmw.mode = 0;
		cpu->rmw.pa[0] = TLB_PA(e, la);
		if (read) v = phys_rd(cpu, cpu->rmw.pa[0], n);
	} else {
		u32 p1 = tlb_phys(cpu, e, la), p2 = tlb_phys(cpu, tlb_get(cpu, cpu->tlb, la + in, 1), la + in);
		cpu->rmw.pa[0] = p1;
		if (is_io(cpu, p1) || p1 > cpu->mem_last) {
			cpu->rmw.mode = 0;
			if (read) v = phys_rd(cpu, p1, n);
		} else {
			cpu->rmw.mode = 1;
			for (int i = 0; i < n; i++) {
				cpu->rmw.pa[i] = (u32)i < in ? p1 + i : p2 + (i - in);
				if (read) v |= phys_rd(cpu, cpu->rmw.pa[i], 1) << (8 * i);
			}
		}
	}
	cpu->rmw.val = v;
	return &cpu->rmw.val;
}
NOINL void rw_commit(CPUI386 *cpu, int n)
{
	if (!cpu->rmw.mode) phys_wr(cpu, cpu->rmw.pa[0], cpu->rmw.val, n);
	else for (int i = 0; i < n; i++) phys_wr(cpu, cpu->rmw.pa[i], (cpu->rmw.val >> (8 * i)) & 0xff, 1);
}
INLINE void *rw_ptr(CPUI386 *cpu, Seg *s, u32 off, int n, int read)
{
	FAST(s, off, n, wtop, wtag) return TLB_HOST(e, la);
	return rw_slow(cpu, s, off, n, read);
}
#define COMMIT(h, n) do { if (UNLIKELY((void *)(h) == (void *)&cpu->rmw.val)) rw_commit(cpu, n); } while (0)

/* --------------------------------------------------------------- segments */
static void set_cpl(CPUI386 *cpu, u32 cpl)
{
	cpu->cpl = cpl;
	cpu->codek = 0x9800 | cpl << 13;
	cpu->segok = 0x39;
	cpu->tlb = cpl == 3 ? cpu->tlbu : cpu->tlbs;
	cpu->l2key = cpu->l2gen | (cpl == 3);
	STK_DROP(cpu);
}
/* everything that depends on the hidden parts of CS and SS */
static void seg_loaded(CPUI386 *cpu, int i)
{
	Seg *s = &cpu->seg[i];
	seg_tops(cpu, s);
	if (i == SS) { cpu->spm = (s->attr & A_BIG) ? 0xffffffffu : 0xffff; STK_DROP(cpu); }
	if (i == CS) {
		cpu->lim = NULL;
		cpu->eipm = (s->attr & A_BIG) ? 0xffffffffu : 0xffff;
		cpu->dasz = (s->attr & A_BIG) ? 32 : 0;
	}
}
#define SYST (STRICT ? cpu->tlb : cpu->tlbs)	/* stack frames of far transfers: the reference uses CPL 0 throughout */

typedef struct { u32 w1, w2; } Desc;
#define DC(sel) (&cpu->dc[(((sel) ^ ((sel) >> 5)) >> 3) & (DC_N - 1)])	/* of 17 ways to mix the bits the one with the fewest misses */
/* Find the place of a descriptor and remember it. NULL: null selector, outside the table, or not simply in RAM (or its page
 * is not in the TLB yet): take the long way, which also raises what has to be raised. */
NOINL VNB386_HOT const u8 *dc_fill(CPUI386 *cpu, u32 sel)
{
	u32 off = sel & 0xfff8, base = cpu->gdt_base, limit = cpu->gdt_limit;
	if (STRICT || sel < 4) return NULL;
	if (sel & 4) { base = cpu->seg[LDT].base; limit = cpu->seg[LDT].limit; }
	if (off + 7 > limit) return NULL;
	base += off;
	Tlb *e = &cpu->tlbs[(base >> 12) & (TLB_N - 1)];
	if (e->rtag != PN(base + 7) && ((base & 4095) > 4088 || !(e = tlb_try(cpu, cpu->tlbs, base, 0)))) return NULL;
	DC(sel)->sel = sel;
	cpu->dcmap |= 1u << (DC(sel) - cpu->dc);
	return DC(sel)->h = TLB_HOST(e, base);
}
INLINE const u8 *dc_get(CPUI386 *cpu, u32 sel) { return LIKELY(DC(sel)->sel == sel) ? DC(sel)->h : dc_fill(cpu, sel); }

/* Fetch a descriptor; false if the selector lies outside its table */
INLINE bool desc_get(CPUI386 *cpu, u32 sel, Desc *d)
{
	u32 off = sel & 0xfff8, base = cpu->gdt_base, limit = cpu->gdt_limit;
	if (!STRICT) {
		const u8 *h = dc_get(cpu, sel & 0xffff);
		if (LIKELY(h != NULL)) { d->w1 = LD32(h); d->w2 = LD32(h + 4); return true; }
	}
	if (sel & 4) { base = cpu->seg[LDT].base; limit = cpu->seg[LDT].limit; }
	if (off + 7 > limit) return false;
	base += off;
	Tlb *e = &cpu->tlbs[(base >> 12) & (TLB_N - 1)];
	if (LIKELY(e->rtag == PN(base + 7))) {
		u8 *h = TLB_HOST(e, base);
		d->w1 = LD32(h);
		d->w2 = LD32(h + 4);
		return true;
	}
	d->w1 = lin_rd(cpu, cpu->tlbs, base, 4);
	d->w2 = lin_rd(cpu, cpu->tlbs, base + 4, 4);
	return true;
}
static void desc_or(CPUI386 *cpu, u32 sel, u32 bits, u32 clear)	/* accessed and busy bits */
{
	u32 la = ((sel & 4) ? cpu->seg[LDT].base : cpu->gdt_base) + (sel & 0xfff8) + 4;
	lin_wr(cpu, cpu->tlbs, la, (lin_rd(cpu, cpu->tlbs, la, 4) & ~clear) | bits, 4);
}
#define D_ATTR(d) (((d).w2 >> 8) & 0xffff)
static u32 desc_limit(Desc d)
{
	u32 l = (d.w2 & 0xf0000) | (d.w1 & 0xffff);
	return (d.w2 & 0x800000) ? l << 12 | 0xfff : l;
}
INLINE u32 desc_base(u32 w1, u32 w2)
{
#ifdef __ARM_FEATURE_DSP			/* three instructions; the compiler needs six */
	u32 t = w2;
	__asm__("bfi %0, %1, #16, #8" : "+r"(t) : "r"(w2));
	__asm__("pkhtb %0, %1, %2, asr #16" : "=r"(t) : "r"(t), "r"(w1));
	return t;
#else
	return w1 >> 16 | (w2 & 0xff) << 16 | (w2 & 0xff000000u);
#endif
}
INLINE void seg_from_desc(Seg *s, u32 sel, Desc d)
{
	s->sel = sel & 0xffff;
	s->base = desc_base(d.w1, d.w2);
	s->limit = desc_limit(d);
	s->attr = D_ATTR(d);
}
static void seg_real(CPUI386 *cpu, int i, u32 sel)
{
	Seg *s = &cpu->seg[i];
	sel &= 0xffff;
	s->sel = sel;
	s->base = sel << 4;
	if (!STRICT || (cpu->fl & F_VM) || i == CS || s->limit < 0xffff) s->limit = 0xffff;	/* else "unreal" mode's limit stays */
	s->attr = 0;
	if (i == CS) { set_cpl(cpu, (cpu->fl & F_VM) ? 3 : 0); cpu->codek = cpu->segok = 0; }
	seg_loaded(cpu, i);
}
/* The short forms below are for builds without STRICT, where the only thing ever asked of a limit is whether it is 0 in a
 * segment with a null selector. They leave `limit' alone when they load any other selector in protected mode. */
INLINE void seg_put(Seg *s, u32 sel, u32 w1, u32 w2)	/* a present data or stack segment, sel > 3 */
{
	s->base = desc_base(w1, w2);
	s->rtop = s->wtop = 0xffffffffu;
	s->attr = (w2 >> 8) & 0xffff;
	s->sel = sel;
}
INLINE void seg_put_real(CPUI386 *cpu, Seg *s, u32 sel)		/* real and V86 mode, not CS or SS */
{
	s->base = sel << 4;
	seg_hb(cpu, s);
	s->rtop = s->wtop = 0xffffffffu;
	s->limit = 0xffff;
	s->attr = 0;
	s->sel = sel;
}
INLINE void seg_put_null(Seg *s) { s->sel = s->base = s->limit = s->attr = s->rtop = s->wtop = 0; }
/* CS from a present code segment, sel > 3. eipm and dasz always belong to attr; the tops of CS are always open. */
INLINE void cs_put(CPUI386 *cpu, u32 sel, u32 w1, u32 w2)
{
	Seg *s = &cpu->seg[CS];
	u32 a = (w2 >> 8) & 0xffff;
	s->sel = sel;
	s->base = desc_base(w1, w2);
	u32 was = s->attr;
	s->attr = a;
	if (UNLIKELY((a ^ was) & A_BIG)) {
		cpu->lim = NULL;
		cpu->eipm = (a & A_BIG) ? 0xffffffffu : 0xffff;
		cpu->dasz = (a & A_BIG) ? 32 : 0;
	}
}
INLINE void cs_put_real(CPUI386 *cpu, u32 sel)	/* from real or V86 mode to the same */
{
	Seg *s = &cpu->seg[CS];
	s->sel = sel;
	s->base = sel << 4;
	s->hb = NULL;			/* fast.S works it out when a CS: prefix wants it (ea_far) */
	s->limit = 0xffff;
	if (UNLIKELY(s->attr)) { s->attr = 0; cpu->lim = NULL; cpu->eipm = 0xffff; cpu->dasz = 0; }
}
/* Load CS from a descriptor the caller has checked; the RPL of sel becomes the CPL */
static void cs_load(CPUI386 *cpu, u32 sel, Desc d)
{
	if (STRICT && !(d.w2 & 0x100)) desc_or(cpu, sel, 0x100, 0);
	Seg *s = &cpu->seg[CS];
	seg_from_desc(s, sel, d);
	set_cpl(cpu, sel & 3);
	if (STRICT) { seg_loaded(cpu, CS); return; }
	seg_tops_pm(s);
	cpu->lim = NULL;
	cpu->eipm = (s->attr & A_BIG) ? 0xffffffffu : 0xffff;
	cpu->dasz = (s->attr & A_BIG) ? 32 : 0;
}
/* Check a stack selector for privilege level pl and build its Seg; faults with vector vec */
#define CHECKED (STRICT && !cpu->by_host)
static void ss_check(CPUI386 *cpu, Seg *out, u32 sel, u32 pl, int vec, u32 ext)
{
	Desc d;
	u32 err = (sel & 0xfffc) | ext;
	if (CHECKED && !(sel & 0xfffc)) raise_(cpu, vec, vec == X_TS ? err : 0);
	if (!desc_get(cpu, sel, &d)) raise_(cpu, vec, err);
	u32 a = D_ATTR(d);
	if (CHECKED && ((sel & 3) != pl || A_DPL(a) != pl || (a & (A_S | A_CODE | A_RW)) != (A_S | A_RW))) raise_(cpu, vec, err);
	if ((sel & 0xfffc) && !(a & A_P)) raise_(cpu, X_SS, err);
	if (CHECKED && !(a & 1)) desc_or(cpu, sel, 0x100, 0);
	seg_from_desc(out, sel, d);
	seg_tops(cpu, out);
}
#define DATASEG(i) (0x39 >> (i) & 1)		/* ES DS FS GS */
static void dc0_fill(CPUI386 *cpu)
{
	u32 b = cpu->gdt_base;
	Tlb *e = &cpu->tlbs[(b >> 12) & (TLB_N - 1)];
	if (cpu->gdt_limit < 7) return;
	if (e->rtag != PN(b + 7) && ((b & 4095) > 4088 || !(e = tlb_try(cpu, cpu->tlbs, b, 0)))) return;
	cpu->dc0 = TLB_HOST(e, b);
}
#define BIG_MASK(s) (((s)->attr & A_BIG) ? 0xffffffffu : 0xffffu)

/* MOV/POP/Lxx to a segment register, LLDT, LTR */
NOINL VNB386_HOT void seg_load_full(CPUI386 *cpu, int i, u32 sel)
{
	sel &= 0xffff;
	if (!PM_()) {
		if (!STRICT && DATASEG(i)) { seg_put_real(cpu, &cpu->seg[i], sel); return; }
		seg_real(cpu, i, sel);
		if (i == LDT) dc_flush(cpu);
		return;
	}
	if (!STRICT && DATASEG(i)) {
		if (sel < 4 && cpu->dc0 && !(LD32(cpu->dc0) | LD32(cpu->dc0 + 4))) {
			seg_put_null(&cpu->seg[i]);
			cpu->seg[i].sel = sel;
			return;
		}
		const u8 *h = dc_fill(cpu, sel);
		u32 w2;
		if (h && ((w2 = LD32(h + 4)) & 0x9000) == 0x9000) { seg_put(&cpu->seg[i], sel, LD32(h), w2); return; }
		if (sel < 4) dc0_fill(cpu);
	}
	if (i == SS) {
		Seg s;
		ss_check(cpu, &s, sel, cpu->cpl, X_GP, 0);
		cpu->seg[SS] = s;
		seg_loaded(cpu, SS);
		return;
	}
	Desc d;
	u32 err = sel & 0xfffc, a;
	if (CHECKED && !err) { d.w1 = d.w2 = 0; goto load; }
	if (!desc_get(cpu, sel, &d)) raise_(cpu, X_GP, err);
	a = D_ATTR(d);
	if (err) {
		if (i <= GS) {
			if (!(a & A_S)) raise_(cpu, X_GP, err);
			if (CHECKED) {
				if ((a & (A_CODE | A_RW)) == A_CODE) raise_(cpu, X_GP, err);
				if ((a & (A_CODE | A_CONF)) != (A_CODE | A_CONF) && (A_DPL(a) < cpu->cpl || A_DPL(a) < (sel & 3)))
					raise_(cpu, X_GP, err);
			}
		} else if (CHECKED) {
			u32 ty = a & 0x1f;
			if ((sel & 4) || (i == LDT ? ty != 2 : ty != 1 && ty != 9)) raise_(cpu, X_GP, err);
		}
		if (!(a & A_P)) raise_(cpu, X_NP, err);
		if (CHECKED && i <= GS && !(a & 1)) desc_or(cpu, sel, 0x100, 0);
		if (CHECKED && i == TR) { desc_or(cpu, sel, 0x200, 0); d.w2 |= 0x200; }
	}
load:
	seg_from_desc(&cpu->seg[i], sel, d);
	if (i == CS) set_cpl(cpu, sel & 3);
	if (!STRICT && i != CS) seg_tops_pm(&cpu->seg[i]);
	else seg_loaded(cpu, i);
	if (i == LDT) dc_flush(cpu);
}
/* the common case: a data segment, present, protected mode, its place known */
NOINL VNB386_HOT void seg_load(CPUI386 *cpu, int i, u32 sel)
{
	if (!STRICT && LIKELY(DC(sel)->sel == sel && (cpu->segok >> i & 1))) {
		const u8 *h = DC(sel)->h;
		u32 w2 = LD32(h + 4);
		if (LIKELY((w2 & 0x9000) == 0x9000)) { seg_put(&cpu->seg[i], sel, LD32(h), w2); return; }	/* P and S */
	}
	seg_load_full(cpu, i, sel);
}
static void mode_changed(CPUI386 *cpu)
{
	STK_DROP(cpu);
	ea_mode(cpu);
	for (int i = 0; i < 8; i++) seg_tops(cpu, &cpu->seg[i]);
}

/* ------------------------------------------------------ control transfers
 * These work on cpu->next_ip (the return address on entry, the target on exit). All checks come first, then the
 * stack writes (below SP, harmless if one of them faults), then the registers. */
#define R32_(i) (cpu->r[i].d)
typedef struct { Seg *s; Tlb *t; u32 sp, mask; int n; } Stk;
static void stk_push(CPUI386 *cpu, Stk *k, u32 v)
{
	k->sp -= k->n;
	mem_wr(cpu, k->t, k->s, k->sp & k->mask, v, k->n);
}
static u32 stk_pop(CPUI386 *cpu, Stk *k)
{
	u32 v = mem_rd(cpu, k->t, k->s, k->sp & k->mask, k->n);
	k->sp += k->n;
	return v;
}
/* Host address of a frame of len bytes at the stack pointer value sp, if it lies in one page and needs no closer look */
INLINE u8 *frame(CPUI386 *cpu, Seg *s, Tlb *t, u32 sp, u32 mask, u32 len, int wr)
{
	sp &= mask;
	if (sp + (len - 1) > mask || sp + (len - 1) >= (wr ? s->wtop : s->rtop)) return NULL;
	u32 la = s->base + sp;
	Tlb *e = &t[(la >> 12) & (TLB_N - 1)];
	/* sp + len beyond 2^32 is no wrap to look out for: the linear address wraps in the same place */
	if (STRICT && sp + (len - 1) < sp) return NULL;
	if (UNLIKELY((wr ? e->wtag : e->rtag) != PN(la + (len - 1))) && (PN(la) != PN(la + (len - 1)) || !(e = tlb_try(cpu, t, la, wr)))) return NULL;
	u8 *h = TLB_HOST(e, la);
	if (!h) __builtin_unreachable();
	return h;
}
INLINE void frame_put(u8 *h, int i, u32 v, int n) { if (n == 2) ST16(h + 2 * i, v); else ST32(h + 4 * i, v); }
INLINE u32 frame_get(const u8 *h, int i, int n) { return n == 2 ? LD16(h + 2 * i) : LD32(h + 4 * i); }
/* Push CS and the return address: far CALL within a level */
static void push_cs_ip(CPUI386 *cpu, Stk *k, u32 cs, u32 ip)
{
	const int n = k->n;
	u8 *h = frame(cpu, k->s, k->t, k->sp - 2 * n, k->mask, 2 * n, 1);
	if (LIKELY(h != NULL)) {
		frame_put(h, 1, cs, n);
		frame_put(h, 0, ip, n);
		k->sp -= 2 * n;
		return;
	}
	stk_push(cpu, k, cs);
	stk_push(cpu, k, ip);
}
INLINE void sp_set(CPUI386 *cpu, u32 v, u32 mask) { cpu->r[SP].d = (cpu->r[SP].d & ~mask) | (v & mask); }
static Stk stk_cur(CPUI386 *cpu, int n)
{
	Stk k = { &cpu->seg[SS], SYST, cpu->r[SP].d, BIG_MASK(&cpu->seg[SS]), n };
	return k;
}

/* SS:ESP for an inner privilege level from the current TSS */
static u32 tss_stack(CPUI386 *cpu, u32 pl, Seg *ss, u32 ext)
{
	Seg *tr = &cpu->seg[TR];
	u32 sp, sel;
	int big = tr->attr & 8;
	if (STRICT && (big ? 8 * pl + 11 : 4 * pl + 5) > tr->limit) raise_(cpu, X_TS, (tr->sel & 0xfffc) | ext);
	if (big) {
		sp = lin_rd(cpu, cpu->tlbs, tr->base + 4 + 8 * pl, 4);
		sel = lin_rd(cpu, cpu->tlbs, tr->base + 8 + 8 * pl, 2);
	} else {
		sp = lin_rd(cpu, cpu->tlbs, tr->base + 2 + 4 * pl, 2);
		sel = lin_rd(cpu, cpu->tlbs, tr->base + 4 + 4 * pl, 2);
	}
	ss_check(cpu, ss, sel, pl, STRICT ? X_TS : X_GP, STRICT ? ext : 0);
	return sp;
}

enum { TSW_JMP, TSW_CALL, TSW_IRET };
/* Task switch to selector sel (a TSS descriptor). Both the 286 and the 386 layout. */
COLD void task_switch(CPUI386 *cpu, u32 sel, int why, u32 ext)
{
	Desc d;
	Tlb *ts = cpu->tlbs;
	Seg *tr = &cpu->seg[TR];
	u32 err = (sel & 0xfffc) | ext, i, v[17], oldsel = tr->sel;
	int bad = why == TSW_IRET ? X_TS : X_GP;
	if ((sel & 4) || !desc_get(cpu, sel, &d)) raise_(cpu, bad, err);
	u32 ty = D_ATTR(d) & 0x1f;
	if ((ty & ~8u) != (why == TSW_IRET ? 3u : 1u)) raise_(cpu, bad, err);
	if (!(d.w2 & 0x8000)) raise_(cpu, X_NP, err);
	int big = ty & 8, obig = tr->attr & 8;
	if (desc_limit(d) < (big ? 103u : 43u)) raise_(cpu, X_TS, err);
	Seg ntr;
	seg_from_desc(&ntr, sel, d);

	/* read the new state first: a page fault here leaves the old task intact */
	static const u8 o32[17] = { 0x20, 0x24, 0x28, 0x2c, 0x30, 0x34, 0x38, 0x3c, 0x40, 0x44, 0x48, 0x4c, 0x50, 0x54, 0x58, 0x5c, 0x60 };
	static const u8 o16[17] = { 14, 16, 18, 20, 22, 24, 26, 28, 30, 32, 34, 36, 38, 40, 0, 0, 42 };
	for (i = 0; i < 17; i++)
		v[i] = big ? lin_rd(cpu, ts, ntr.base + o32[i], 4) : o16[i] ? lin_rd(cpu, ts, ntr.base + o16[i], 2) : 0;
	u32 ncr3 = big ? lin_rd(cpu, ts, ntr.base + 0x1c, 4) : cpu->cr3;

	/* save the old state */
	u32 f = get_flags(cpu);
	if (why == TSW_IRET) f &= ~F_NT;
	for (i = 0; i < 16; i++) {
		u32 x = i == 0 ? cpu->next_ip : i == 1 ? f : i < 10 ? cpu->r[i - 2].d : cpu->seg[i - 10].sel;
		if (obig) lin_wr(cpu, ts, tr->base + o32[i], x, 4);
		else if (o16[i]) lin_wr(cpu, ts, tr->base + o16[i], x, 2);
	}
	if (why != TSW_CALL) desc_or(cpu, oldsel, 0, 0x200);
	if (why != TSW_IRET) desc_or(cpu, sel, 0x200, 0);
	if (why == TSW_CALL) lin_wr(cpu, ts, ntr.base, oldsel, big ? 4 : 2);

	ntr.attr |= 2;
	*tr = ntr;
	seg_loaded(cpu, TR);
	cpu->cr0 |= CR0_TS;
	if (big && ncr3 != cpu->cr3) cpu->cr3 = ncr3;
	tlb_flush(cpu);
	for (i = 0; i < 8; i++) cpu->r[i].d = big ? v[2 + i] : v[2 + i] | 0xffff0000u;
	set_flags(cpu, (big ? v[1] : v[1]) | (why == TSW_CALL ? F_NT : 0));
	cpu->next_ip = cpu->ip = v[0];
	cpu->pc0 = NULL;

	/* from here on faults belong to the new task */
	if (cpu->fl & F_VM) {
		for (i = 0; i < 6; i++) seg_real(cpu, i, v[10 + i]);
		mode_changed(cpu);
		return;
	}
	set_cpl(cpu, v[10 + CS] & 3);
	mode_changed(cpu);
	Desc ld = { 0, 0 };
	if (v[16] & 0xfffc) {
		if ((v[16] & 4) || !desc_get(cpu, v[16], &ld) || (D_ATTR(ld) & 0x9f) != 0x82) raise_(cpu, X_TS, (v[16] & 0xfffc) | ext);
	}
	seg_from_desc(&cpu->seg[LDT], v[16], ld);
	seg_loaded(cpu, LDT);
	dc_flush(cpu);
	Desc cd;
	if (!desc_get(cpu, v[10 + CS], &cd) || (D_ATTR(cd) & (A_S | A_CODE)) != (A_S | A_CODE)) raise_(cpu, X_TS, (v[10 + CS] & 0xfffc) | ext);
	if (!(D_ATTR(cd) & A_P)) raise_(cpu, X_NP, (v[10 + CS] & 0xfffc) | ext);
	cs_load(cpu, v[10 + CS] & 0xffff, cd);
	seg_load(cpu, SS, v[10 + SS]);
	seg_load(cpu, ES, v[10 + ES]);
	seg_load(cpu, DS, v[10 + DS]);
	seg_load(cpu, FS, v[10 + FS]);
	seg_load(cpu, GS, v[10 + GS]);
}

/* What 16-bit Windows does all day: far CALL, JMP and RET in protected mode to a present, nonconforming code segment of
 * the same level, with the stack frame in one page. True if done; false: nothing touched, take the full way. */
INLINE bool plain_code(CPUI386 *cpu, u32 sel, Desc *d)
{
	if ((sel & 3) != cpu->cpl || sel < 4 || !desc_get(cpu, sel, d)) return false;
	if (STRICT && !(d->w2 & 0x100)) return false;
	/* P = 1, DPL = CPL, S = 1, code, not conforming */
	return (d->w2 & 0xfc00) == (0x9800 | cpu->cpl << 13);
}
NOINL VNB386_HOT bool far_to_any(CPUI386 *cpu, u32 sel, u32 off, int n, int call)
{
	Desc d;
	if (!STRICT && !PM_()) {
		sel &= 0xffff;
		if (call) {
			u32 sp = R32_(SP), k = cpu->spm;
			u8 *h = frame(cpu, &cpu->seg[SS], cpu->tlb, sp - 2 * n, k, 2 * n, 1);
			if (!h) return false;
			frame_put(h, 1, cpu->seg[CS].sel, n);
			frame_put(h, 0, cpu->next_ip, n);
			R32_(SP) = (sp & ~k) | ((sp - 2 * n) & k);
		}
		if (cpu->codek) seg_real(cpu, CS, sel); else cs_put_real(cpu, sel);
		cpu->next_ip = off;
		return true;
	}
	if (!PM_() || !plain_code(cpu, sel & 0xffff, &d) || (STRICT && off > desc_limit(d))) return false;
	if (call) {
		Seg *ss = &cpu->seg[SS];
		u32 sp = R32_(SP), k = cpu->spm;
		u8 *h = frame(cpu, ss, SYST, sp - 2 * n, k, 2 * n, 1);
		if (!h) return false;
		frame_put(h, 1, cpu->seg[CS].sel, n);
		frame_put(h, 0, cpu->next_ip, n);
		R32_(SP) = (sp & ~k) | ((sp - 2 * n) & k);
	}
	cs_load(cpu, sel & 0xffff, d);
	cpu->next_ip = off;
	return true;
}
/* the same for a 16-bit far CALL with the descriptor's place known: nearly all of them */
NOINL VNB386_HOT bool far_call16(CPUI386 *cpu, u32 sel, u32 off)
{
	const u8 *d = DC(sel)->h;
	if (UNLIKELY(DC(sel)->sel != sel)) return far_to_any(cpu, sel, off, 2, 1);
	u32 w1 = LD32(d), w2 = LD32(d + 4), cs = cpu->seg[CS].sel, sp = R32_(SP), k = cpu->spm;	/* (the frame may fall on the descriptor) */
	if (UNLIKELY((w2 & 0xfc00) != cpu->codek || ((sel ^ cs) & 3))) return far_to_any(cpu, sel, off, 2, 1);
	u8 *h = frame(cpu, &cpu->seg[SS], cpu->tlbs, sp - 4, k, 4, 1);
	if (UNLIKELY(!h)) return false;
	ST32(h, (cpu->next_ip & 0xffff) | cs << 16);
	R32_(SP) = (sp & ~k) | ((sp - 4) & k);
	cpu->next_ip = off;
	cs_put(cpu, sel, w1, w2);
	return true;
}
NOINL VNB386_HOT bool far_jmp16(CPUI386 *cpu, u32 sel, u32 off)
{
	const u8 *d = DC(sel)->h;
	if (UNLIKELY(DC(sel)->sel != sel)) return far_to_any(cpu, sel, off, 2, 0);
	u32 w2 = LD32(d + 4);
	if (UNLIKELY((w2 & 0xfc00) != cpu->codek || ((sel ^ cpu->seg[CS].sel) & 3))) return far_to_any(cpu, sel, off, 2, 0);
	cpu->next_ip = off;
	cs_put(cpu, sel, LD32(d), w2);
	return true;
}
INLINE bool far_to_plain(CPUI386 *cpu, u32 sel, u32 off, int n, int call)
{
	if (STRICT || n != 2) return far_to_any(cpu, sel, off, n, call);
	return call ? far_call16(cpu, sel, off) : far_jmp16(cpu, sel, off);
}
NOINL VNB386_HOT bool far_ret_any(CPUI386 *cpu, int n, u32 imm)
{
	Desc d;
	u32 sp = R32_(SP), k = cpu->spm, sel, ip;
	if (!STRICT && !PM_()) {
		const u8 *h = frame(cpu, &cpu->seg[SS], cpu->tlb, sp, k, 2 * n, 0);
		if (!h) return false;
		sel = frame_get(h, 1, n) & 0xffff;
		cpu->next_ip = frame_get(h, 0, n);
		R32_(SP) = (sp & ~k) | ((sp + 2 * n + imm) & k);
		if (cpu->codek) seg_real(cpu, CS, sel); else cs_put_real(cpu, sel);
		return true;
	}
	if (!PM_()) return false;
	const u8 *h = frame(cpu, &cpu->seg[SS], SYST, sp, k, 2 * n, 0);
	if (!h) return false;
	ip = frame_get(h, 0, n);
	sel = frame_get(h, 1, n) & 0xffff;
	if (!plain_code(cpu, sel, &d) || (STRICT && ip > desc_limit(d))) return false;
	R32_(SP) = (sp & ~k) | ((sp + 2 * n + imm) & k);
	cs_load(cpu, sel, d);
	cpu->next_ip = ip;
	return true;
}
NOINL VNB386_HOT bool far_ret16(CPUI386 *cpu, u32 imm)
{
	u32 sp = R32_(SP), k = cpu->spm, sel, v, w2;
	const u8 *h, *d;
	if (UNLIKELY(!cpu->codek)) return far_ret_any(cpu, 2, imm);
	h = frame(cpu, &cpu->seg[SS], cpu->tlbs, sp, k, 4, 0);
	if (UNLIKELY(!h)) return false;
	v = LD32(h);
	sel = v >> 16;
	if (UNLIKELY(DC(sel)->sel != sel)) return far_ret_any(cpu, 2, imm);
	d = DC(sel)->h;
	w2 = LD32(d + 4);
	if (UNLIKELY((w2 & 0xfc00) != cpu->codek || ((sel ^ cpu->seg[CS].sel) & 3))) return false;
	R32_(SP) = (sp & ~k) | ((sp + 4 + imm) & k);
	cpu->next_ip = v & 0xffff;
	cs_put(cpu, sel, LD32(d), w2);
	return true;
}
INLINE bool far_ret_plain(CPUI386 *cpu, int n, u32 imm) { return STRICT || n != 2 ? far_ret_any(cpu, n, imm) : far_ret16(cpu, imm); }

/* Far JMP (call = 0) or CALL; n = operand size in bytes */
NOINL void far_to(CPUI386 *cpu, u32 sel, u32 off, int n, int call)
{
	u32 ret = cpu->next_ip, oldcs = cpu->seg[CS].sel;
	sel &= 0xffff;
	if (!PM_()) {
		if (call) {
			Stk k = stk_cur(cpu, n);
			k.t = cpu->tlb;
			push_cs_ip(cpu, &k, oldcs, ret);
			sp_set(cpu, k.sp, k.mask);
		}
		seg_real(cpu, CS, sel);
		cpu->next_ip = off;
		return;
	}
	Desc d;
	u32 err = sel & 0xfffc, a, cpl = cpu->cpl;
	if (!err) GP0();
	if (!desc_get(cpu, sel, &d)) raise_(cpu, X_GP, err);
	a = D_ATTR(d);
	if (!STRICT && !(a & A_P)) raise_(cpu, X_NP, err);
	if (a & A_S) {
		if (!(a & A_CODE)) raise_(cpu, X_GP, err);
		if (a & A_CONF) { if (A_DPL(a) > cpl) raise_(cpu, X_GP, err); }
		else if ((sel & 3) > cpl || A_DPL(a) != cpl) raise_(cpu, X_GP, err);
		if (!(a & A_P)) raise_(cpu, X_NP, err);
		if (STRICT && off > desc_limit(d)) GP0();
		if (call) {
			Stk k = stk_cur(cpu, n);
			push_cs_ip(cpu, &k, oldcs, ret);
			sp_set(cpu, k.sp, k.mask);
		}
		cs_load(cpu, err | cpl, d);
		cpu->next_ip = off;
		return;
	}
	/* gates and TSS */
	if (A_DPL(a) < cpl || A_DPL(a) < (sel & 3)) raise_(cpu, X_GP, err);
	u32 ty = a & 15, nsel = d.w1 >> 16;
	if (ty == 1 || ty == 9) { task_switch(cpu, sel, call ? TSW_CALL : TSW_JMP, 0); return; }
	if (ty != 4 && ty != 5 && ty != 12) raise_(cpu, X_GP, err);
	if (!(a & A_P)) raise_(cpu, X_NP, err);
	if (ty == 5) { task_switch(cpu, nsel, call ? TSW_CALL : TSW_JMP, 0); return; }

	Desc c;
	u32 cerr = nsel & 0xfffc, ca, dpl, wc = d.w2 & 31;
	int gn = ty == 12 ? 4 : 2;
	off = gn == 4 ? (d.w1 & 0xffff) | (d.w2 & 0xffff0000u) : d.w1 & 0xffff;
	if (!cerr) GP0();
	if (!desc_get(cpu, nsel, &c)) raise_(cpu, X_GP, cerr);
	ca = D_ATTR(c);
	dpl = A_DPL(ca);
	if ((ca & (A_S | A_CODE)) != (A_S | A_CODE) || dpl > cpl) raise_(cpu, X_GP, cerr);
	if (STRICT && !call && !(ca & A_CONF) && dpl != cpl) raise_(cpu, X_GP, cerr);
	if (!(ca & A_P)) raise_(cpu, X_NP, cerr);
	if (!(ca & A_CONF) && dpl < cpl) {
		u32 par[31], i, oldsp = cpu->r[SP].d, oldss = cpu->seg[SS].sel;
		Stk o = stk_cur(cpu, gn);
		for (i = 0; i < wc; i++) par[i] = stk_pop(cpu, &o);
		Seg nss;
		u32 nsp = tss_stack(cpu, dpl, &nss, 0);
		Stk k = { &nss, dpl == 3 ? cpu->tlbu : cpu->tlbs, nsp, BIG_MASK(&nss), gn };
		if (call) {
			stk_push(cpu, &k, oldss);
			stk_push(cpu, &k, oldsp);
			for (i = wc; i-- > 0;) stk_push(cpu, &k, par[i]);
			stk_push(cpu, &k, oldcs);
			stk_push(cpu, &k, ret);
		}
		cpu->r[SP].d = nsp;
		sp_set(cpu, k.sp, k.mask);
		cpu->seg[SS] = nss;
		seg_loaded(cpu, SS);
		cs_load(cpu, cerr | dpl, c);
	} else {
		if (call) {
			Stk k = stk_cur(cpu, gn);
			push_cs_ip(cpu, &k, oldcs, ret);
			sp_set(cpu, k.sp, k.mask);
		}
		cs_load(cpu, cerr | cpl, c);
	}
	cpu->next_ip = off;
}

/* The flags an IRET loads: f from the stack, of the present ones */
INLINE u32 iret_flags(CPUI386 *cpu, u32 f, int n)
{
	u32 keep = n == 2 ? 0xffff0000u : 0;
	if (!PM_()) keep |= F_VM | 0x180000 | ((cpu->fl & F_VM) ? F_IOPL : 0);	/* V86 keeps IOPL, neither changes VM */
	else {
		if (cpu->cpl > 0) keep |= F_IOPL | F_VM;
		if (IOPL_() < cpu->cpl) keep |= F_IF;
	}
	return (cpu->fl & keep) | (f & ~(keep & ~F_ARITH));	/* the arithmetic flags always come from the stack */
}
/* IRET without surprises: the frame in one page that is in the TLB, descriptors present and of the usual kind. Real mode,
 * V86, same level, to an outer level, from level 0 to V86. False: nothing touched, take the full way. */
static VNB386_HOT bool iret_quick(CPUI386 *cpu, int n)
{
	const u32 sp = R32_(SP), k = cpu->spm, fl = cpu->fl;
	const u8 *h, *d, *ds;
	u32 ip, sel, f, w2, s2, i;
	if (STRICT) return false;
	if (!cpu->codek) {
		if (PM_() || ((fl & F_VM) && IOPL_() < 3)) return false;
		h = frame(cpu, &cpu->seg[SS], cpu->tlb, sp, k, 3 * n, 0);
		if (!h) return false;
		f = iret_flags(cpu, frame_get(h, 2, n), n);
		cs_put_real(cpu, frame_get(h, 1, n) & 0xffff);
		cpu->next_ip = frame_get(h, 0, n);
		R32_(SP) = (sp & ~k) | ((sp + 3 * n) & k);
		set_flags(cpu, f);
		return true;
	}
	if ((fl & (F_NT | F_VM)) || !(cpu->cr0 & CR0_PE)) return false;
	h = frame(cpu, &cpu->seg[SS], cpu->tlbs, sp, k, 3 * n, 0);
	if (!h) return false;
	ip = frame_get(h, 0, n);
	sel = frame_get(h, 1, n) & 0xffff;
	f = iret_flags(cpu, frame_get(h, 2, n), n);
	if (n == 4 && (f & F_VM)) {
		static const u8 to[4] = { ES, DS, FS, GS };
		h = frame(cpu, &cpu->seg[SS], cpu->tlbs, sp, k, 36, 0);
		if (!h) return false;
		set_flags(cpu, f);
		seg_real(cpu, CS, sel);
		seg_put_real(cpu, &cpu->seg[SS], LD32(h + 16) & 0xffff);
		cpu->spm = 0xffff;
		STK_DROP(cpu);
		for (i = 0; i < 4; i++) seg_put_real(cpu, &cpu->seg[to[i]], LD32(h + 20 + 4 * i) & 0xffff);
		R32_(SP) = LD32(h + 12);
		cpu->next_ip = ip & 0xffff;
		return true;
	}
	u32 rpl = sel & 3;
	if (rpl < cpu->cpl || !(d = dc_get(cpu, sel))) return false;
	w2 = LD32(d + 4);
	if ((w2 & 0xfc00) != (0x9800 | rpl << 13)) return false;
	if (rpl == cpu->cpl) {
		R32_(SP) = (sp & ~k) | ((sp + 3 * n) & k);
	} else {
		h = frame(cpu, &cpu->seg[SS], cpu->tlbs, sp, k, 5 * n, 0);
		if (!h) return false;
		u32 nss = frame_get(h, 4, n) & 0xffff, nsp = frame_get(h, 3, n);
		if (!(ds = dc_get(cpu, nss))) return false;
		s2 = LD32(ds + 4);
		if (!(s2 & 0x8000)) return false;
		set_cpl(cpu, rpl);
		seg_put(&cpu->seg[SS], nss, LD32(ds), s2);
		cpu->spm = BIG_MASK(&cpu->seg[SS]);
		STK_DROP(cpu);
		sp_set(cpu, nsp, cpu->spm);
		for (i = ES; i <= GS; i++) {
			u32 a = cpu->seg[i].attr;
			if (!DATASEG(i) || A_DPL(a) >= rpl || (a & (A_CODE | A_CONF)) == (A_CODE | A_CONF)) continue;
			seg_put_null(&cpu->seg[i]);
		}
	}
	cs_put(cpu, sel, LD32(d), w2);
	set_flags(cpu, f);
	cpu->next_ip = ip;
	return true;
}
NOINL void far_ret(CPUI386 *cpu, int n, u32 imm, int iret);
/* IRETD from level 0, which is how the VMM of enhanced-mode Windows (VMM\VMTRAP.ASM) goes back into a VM: to V86 mode here, to an
 * outer level or its own in iret_quick() */
INLINE void vm_seg(Seg *s, u32 sel) { s->sel = sel; s->base = sel << 4; s->rtop = s->wtop = 0xffffffffu; s->limit = 0xffff; s->attr = 0; }
NOINL VNB386_HOT void iret32(CPUI386 *cpu)
{
	const u32 fl = cpu->fl;
	const u8 *h;
	u32 f;
	if (STRICT || UNLIKELY(cpu->codek != 0x9800 || (fl & F_NT) || !(cpu->cr0 & CR0_PE))) goto full;
	h = frame(cpu, &cpu->seg[SS], cpu->tlbs, R32_(SP), cpu->spm, 12, 0);
	if (UNLIKELY(!h || !((f = LD32(h + 8) & cpu->flmask) & F_VM))) goto full;
	h = frame(cpu, &cpu->seg[SS], cpu->tlbs, R32_(SP), cpu->spm, 36, 0);
	if (UNLIKELY(!h)) goto full;
	vm_seg(&cpu->seg[CS], LD16(h + 4));
	vm_seg(&cpu->seg[SS], LD16(h + 16));
	vm_seg(&cpu->seg[ES], LD16(h + 20));
	vm_seg(&cpu->seg[DS], LD16(h + 24));
	vm_seg(&cpu->seg[FS], LD16(h + 28));
	vm_seg(&cpu->seg[GS], LD16(h + 32));
	cpu->next_ip = LD16(h);
	R32_(SP) = LD32(h + 12);
	cpu->fl = (f & ~F_ARITH) | 2;
	set_cpl(cpu, 3);
	cpu->codek = cpu->segok = 0;
	cpu->spm = cpu->eipm = 0xffff;
	cpu->dasz = 0;
	cpu->lim = NULL;
	set_arith(cpu, f);
	return;
full:
	far_ret(cpu, 4, 0, 1);
}
/* 16-bit IRET in protected mode to the same level: what ends an INT 21h, 2Fh ... of 16-bit Windows */
NOINL VNB386_HOT void iret16(CPUI386 *cpu)
{
	u32 sp = R32_(SP), k = cpu->spm, sel, v, w2, keep, f, fl = cpu->fl;
	const u8 *h, *d;
	if (STRICT) goto full;
	if (!cpu->codek) {		/* V86 mode, or real mode */
		keep = fl & F_VM ? 0xffff3002u : 0xffff0002u;
		if (UNLIKELY(PM_() || ((fl & F_VM) && IOPL_() < 3) || !(h = frame(cpu, &cpu->seg[SS], cpu->tlb, sp, k, 6, 0)))) goto full;
		v = LD32(h);
		f = LD16(h + 4);
		R32_(SP) = (sp & ~k) | ((sp + 6) & k);
		cpu->next_ip = v & 0xffff;
		cs_put_real(cpu, v >> 16);
		cpu->fl = (fl & keep) | (f & ~keep & 0x7700);
		set_arith(cpu, f);
		return;
	}
	if (UNLIKELY(fl & F_NT)) goto full;
	h = frame(cpu, &cpu->seg[SS], cpu->tlbs, sp, k, 6, 0);
	if (UNLIKELY(!h)) goto full;
	v = LD32(h);
	sel = v >> 16;
	if (UNLIKELY(DC(sel)->sel != sel)) goto full;
	d = DC(sel)->h;
	w2 = LD32(d + 4);
	if (UNLIKELY((w2 & 0xfc00) != cpu->codek || ((sel ^ cpu->seg[CS].sel) & 3))) goto full;
	f = LD16(h + 4);
	keep = 0xffff0002u;
	if (cpu->cpl) {
		keep |= F_IOPL;
		if (IOPL_() < cpu->cpl) keep |= F_IF;
	}
	R32_(SP) = (sp & ~k) | ((sp + 6) & k);
	cpu->next_ip = v & 0xffff;
	cs_put(cpu, sel, LD32(d), w2);
	cpu->fl = (fl & keep) | (f & ~keep & 0x7700);	/* TF IF DF IOPL NT; the arithmetic flags are never in fl */
	set_arith(cpu, f);
	return;
full:
	far_ret(cpu, 2, 0, 1);
}
/* Far RET (iret = 0, imm = bytes to drop) and IRET; n = operand size in bytes */
NOINL void far_ret(CPUI386 *cpu, int n, u32 imm, int iret)
{
	if (iret && LIKELY(iret_quick(cpu, n))) return;
	u32 nf = 0, fl = cpu->fl, cpl = cpu->cpl;
	int pm = PM_();
	if (iret && (cpu->cr0 & CR0_PE) && (fl & F_VM) && IOPL_() < 3) GP0();
	Stk k = stk_cur(cpu, n);
	if (!pm) k.t = cpu->tlb;
	if (iret && pm && (fl & F_NT)) {
		if (cpu->seg[TR].limit == 0 && !(cpu->seg[TR].sel & ~3u)) GP0();	/* no TSS */
		u32 back = lin_rd(cpu, cpu->tlbs, cpu->seg[TR].base, 2);
		if (!(back & 0xfffc)) raise_(cpu, X_TS, 0);
		task_switch(cpu, back, TSW_IRET, 0);
		return;
	}
	u32 nip, ncs, img = 0;
	const u32 words = 2 + iret;
	const u8 *h = frame(cpu, k.s, k.t, k.sp, k.mask, words * n, 0);
	if (LIKELY(h != NULL)) {
		nip = frame_get(h, 0, n);
		ncs = frame_get(h, 1, n) & 0xffff;
		if (iret) img = frame_get(h, 2, n);
		k.sp += words * n;
	} else {
		nip = stk_pop(cpu, &k);
		ncs = stk_pop(cpu, &k) & 0xffff;
		if (iret) img = stk_pop(cpu, &k);
	}
	if (iret) {
		u32 of = get_flags(cpu), keep = n == 2 ? 0xffff0000u : 0;
		nf = img;
		if (!pm) {		/* real mode loads everything but VM; V86 keeps IOPL as well */
			keep |= F_VM | 0x180000 | ((fl & F_VM) ? F_IOPL : 0);
		} else {
			if (cpl > 0) keep |= F_IOPL | F_VM;
			if (IOPL_() < cpl) keep |= F_IF;
		}
		nf = (of & keep) | (nf & ~keep);
	}
	if (!pm) {
		seg_real(cpu, CS, ncs);
		sp_set(cpu, k.sp + imm, k.mask);
		if (iret) set_flags(cpu, nf);
		cpu->next_ip = nip;
		return;
	}
	if (iret && n == 4 && (nf & F_VM)) {	/* to virtual 8086 mode (CPL is 0 here) */
		u32 v[6];
		for (int i = 0; i < 6; i++) v[i] = stk_pop(cpu, &k);	/* ESP SS ES DS FS GS */
		set_flags(cpu, nf);
		seg_real(cpu, CS, ncs);
		seg_real(cpu, SS, v[1]);
		seg_real(cpu, ES, v[2]);
		seg_real(cpu, DS, v[3]);
		seg_real(cpu, FS, v[4]);
		seg_real(cpu, GS, v[5]);
		cpu->r[SP].d = v[0];
		cpu->next_ip = nip & 0xffff;
		return;
	}
	u32 rpl = ncs & 3, err = ncs & 0xfffc, a;
	Desc d;
	if (rpl < cpl) raise_(cpu, X_GP, err);
	if (!err) GP0();
	if (!desc_get(cpu, ncs, &d)) raise_(cpu, X_GP, err);
	a = D_ATTR(d);
	if ((a & (A_S | A_CODE)) != (A_S | A_CODE)) raise_(cpu, X_GP, err);
	if (rpl == cpl) {
		if ((a & A_CONF) ? A_DPL(a) > cpl : A_DPL(a) != cpl) raise_(cpu, X_GP, err);
	} else {
		if ((a & A_CONF) ? (STRICT ? A_DPL(a) > rpl : A_DPL(a) <= cpl) : A_DPL(a) != rpl) raise_(cpu, X_GP, err);
	}
	if (!(a & A_P)) raise_(cpu, X_NP, err);
	if (STRICT && nip > desc_limit(d)) GP0();
	if (rpl == cpl) {
		cs_load(cpu, ncs, d);
		sp_set(cpu, k.sp + imm, k.mask);
	} else {
		k.sp += imm;
		u32 nsp = stk_pop(cpu, &k) + imm, nss = stk_pop(cpu, &k);
		Seg s;
		ss_check(cpu, &s, nss, rpl, X_GP, 0);
		cs_load(cpu, ncs, d);
		cpu->seg[SS] = s;
		seg_loaded(cpu, SS);
		sp_set(cpu, nsp, cpu->spm);
		for (int i = ES; i <= GS; i++) {	/* drop data segments the outer level may not use */
			Seg *q = &cpu->seg[i];
			if (i == CS || i == SS) continue;
			if (((q->attr & A_CODE) && (q->attr & A_CONF)) || A_DPL(q->attr) >= rpl) continue;
			q->sel = q->base = q->limit = q->attr = 0;
			seg_tops(cpu, q);
		}
	}
	if (iret) set_flags(cpu, nf);
	cpu->next_ip = nip;
}

/* The usual interrupt or exception in protected or V86 mode: interrupt or trap gate, plain code segment of this level, or
 * of level 0 with a 386 TSS; everything it touches in the TLB, the new frame in one page. Cannot fault. False: nothing done. */
static VNB386_HOT bool deliver_quick(CPUI386 *cpu, u32 vec, int soft, int haserr, u32 errcode)
{
	u32 la = cpu->idt_base + vec * 8, w1, g2, c1, c2, dpl, n, sp, k, old, words, fl;
	const u8 *h, *d;
	u8 *q;
	if (STRICT || !(cpu->cr0 & CR0_PE) || vec * 8 + 7 > cpu->idt_limit) return false;
	Tlb *e = &cpu->tlbs[(la >> 12) & (TLB_N - 1)];
	if (UNLIKELY(e->rtag != PN(la + 7)) && ((la & 4095) > 4088 || !(e = tlb_try(cpu, cpu->tlbs, la, 0)))) return false;
	h = TLB_HOST(e, la);
	w1 = LD32(h);
	g2 = LD32(h + 4);
	if ((g2 & 0x8600) != 0x8600 || (soft && ((g2 >> 13) & 3) < cpu->cpl)) return false;
	if (!(d = dc_get(cpu, w1 >> 16))) return false;
	c1 = LD32(d);			/* now: the frame may fall on the descriptor */
	c2 = LD32(d + 4);
	dpl = (c2 >> 13) & 3;
	if ((c2 & 0x9c00) != 0x9800 || dpl > cpu->cpl) return false;
	n = (g2 & 0x800) ? 4 : 2;
	fl = cpu->fl;
	if (dpl && (fl & F_VM)) return false;		/* from V86 mode only to level 0: #GP */
	old = R32_(SP);
	if (dpl == cpu->cpl) {
		words = 3 + haserr;
		k = cpu->spm;
		sp = old - words * n;
		if (!(q = frame(cpu, &cpu->seg[SS], cpu->tlbs, sp, k, words * n, 1))) return false;
		if (haserr) { frame_put(q, 0, errcode, n); q += n; }
		frame_put(q, 0, cpu->next_ip, n);
		frame_put(q, 1, cpu->seg[CS].sel, n);
		frame_put(q, 2, fl | get_arith(cpu), n);
		R32_(SP) = (old & ~k) | (sp & k);
	} else {
		static const u8 ds4[4] = { ES, DS, FS, GS };
		Seg *tr = &cpu->seg[TR], nss;
		const u32 vm = fl & F_VM;
		const u8 *ds;
		u32 s2, i;
		if (dpl || n != 4 || !(tr->attr & 8)) return false;
		la = tr->base + 4;
		e = &cpu->tlbs[(la >> 12) & (TLB_N - 1)];
		if (UNLIKELY(e->rtag != PN(la + 7)) && ((la & 4095) > 4088 || !(e = tlb_try(cpu, cpu->tlbs, la, 0)))) return false;
		h = TLB_HOST(e, la);
		sp = LD32(h);
		i = LD16(h + 4);
		if (!(ds = dc_get(cpu, i))) return false;
		s2 = LD32(ds + 4);
		if (!(s2 & 0x8000)) return false;
		if (vm) {
			if (!cpu->dc0) dc0_fill(cpu);
			if (!cpu->dc0 || (LD32(cpu->dc0) | LD32(cpu->dc0 + 4))) return false;
		}
		seg_put(&nss, i, LD32(ds), s2);
		k = BIG_MASK(&nss);
		words = (vm ? 9 : 5) + haserr;
		if (!(q = frame(cpu, &nss, cpu->tlbs, sp - words * 4, k, words * 4, 1))) return false;
		if (haserr) { ST32(q, errcode); q += 4; }
		ST32(q, cpu->next_ip);
		ST32(q + 4, cpu->seg[CS].sel);
		ST32(q + 8, fl | get_arith(cpu));
		ST32(q + 12, old);
		ST32(q + 16, cpu->seg[SS].sel);
		if (vm) for (i = 0; i < 4; i++) {
			Seg *s = &cpu->seg[ds4[i]];
			ST32(q + 20 + 4 * i, s->sel);
			seg_put_null(s);
		}
		R32_(SP) = (sp & ~k) | ((sp - words * 4) & k);
		nss.limit = cpu->seg[SS].limit;
		cpu->seg[SS] = nss;
		cpu->spm = k;
		STK_DROP(cpu);
		set_cpl(cpu, 0);
	}
	cs_put(cpu, ((w1 >> 16) & 0xfffc) | dpl, c1, c2);
	cpu->fl = fl & ~(F_TF | F_RF | F_NT | F_VM | ((g2 & 0x100) ? 0 : F_IF));
	cpu->next_ip = n == 4 ? (w1 & 0xffff) | (g2 & 0xffff0000u) : w1 & 0xffff;
	cpu->trap = false;
	return true;
}
/* Deliver interrupt or exception vec. soft: INT n (the gate's DPL counts). cpu->next_ip is the address to push. */
static void deliver(CPUI386 *cpu, int vec, int soft, int haserr, u32 errcode)
{
	if (LIKELY(deliver_quick(cpu, vec, soft, haserr, errcode))) return;
	u32 ret = cpu->next_ip, fl = get_flags(cpu), ext = !soft;
	u32 oldcs = cpu->seg[CS].sel;
	cpu->trap = false;		/* neither INT n nor a faulting instruction is traced */
	if (!(cpu->cr0 & CR0_PE)) {
		u32 v = lin_rd(cpu, cpu->tlbs, cpu->idt_base + vec * 4, 4);
		Stk k = stk_cur(cpu, 2);
		stk_push(cpu, &k, fl);
		push_cs_ip(cpu, &k, oldcs, ret);
		sp_set(cpu, k.sp, k.mask);
		seg_real(cpu, CS, v >> 16);
		cpu->fl &= ~(F_IF | F_TF);
		cpu->next_ip = v & 0xffff;
		return;
	}
	u32 off = vec * 8, gerr = off | 2 | ext;
	if (off + 7 > cpu->idt_limit) raise_(cpu, X_GP, gerr);
	Desc g, c;
	g.w1 = lin_rd(cpu, cpu->tlbs, cpu->idt_base + off, 4);
	g.w2 = lin_rd(cpu, cpu->tlbs, cpu->idt_base + off + 4, 4);
	u32 ga = D_ATTR(g), ty = ga & 0x1f;
	if (!STRICT) ty &= 15;
	if (ty != 5 && ty != 6 && ty != 7 && ty != 14 && ty != 15) raise_(cpu, X_GP, gerr);
	if (soft && A_DPL(ga) < cpu->cpl) raise_(cpu, X_GP, off | 2);
	if (!(ga & A_P)) raise_(cpu, X_NP, gerr);
	u32 ncs = g.w1 >> 16;
	if (ty == 5) {
		task_switch(cpu, ncs, TSW_CALL, ext);
		if (haserr) {
			Stk k = stk_cur(cpu, (cpu->seg[TR].attr & 8) ? 4 : 2);
			k.t = cpu->tlb;
			stk_push(cpu, &k, errcode);
			sp_set(cpu, k.sp, k.mask);
		}
		return;
	}
	int n = (ty & 8) ? 4 : 2;
	u32 nip = n == 4 ? (g.w1 & 0xffff) | (g.w2 & 0xffff0000u) : g.w1 & 0xffff;
	u32 cerr = (ncs & 0xfffc) | ext, a, dpl, cpl = cpu->cpl;
	if (!(ncs & 0xfffc)) raise_(cpu, X_GP, ext);
	if (!desc_get(cpu, ncs, &c)) raise_(cpu, X_GP, STRICT ? cerr : ext);
	a = D_ATTR(c);
	dpl = A_DPL(a);
	if ((a & (A_S | A_CODE)) != (A_S | A_CODE) || dpl > cpl) raise_(cpu, X_GP, cerr);
	if (!(a & A_P)) raise_(cpu, X_NP, STRICT ? cerr : ncs & 0xfffc);
	int vm = (cpu->fl & F_VM) != 0;
	if (vm && ((a & A_CONF) || dpl != 0)) raise_(cpu, X_GP, cerr);
	if (!(a & A_CONF) && dpl < cpl) {
		Seg nss;
		u32 savefl = cpu->fl, oldss = cpu->seg[SS].sel, oldsp = cpu->r[SP].d, i;
		u32 nsp = tss_stack(cpu, dpl, &nss, ext);
		if (vm) {	/* seg_tops looked at the flags: judge the new stack as protected mode's */
			cpu->fl &= ~F_VM;
			seg_tops(cpu, &nss);
			cpu->fl = savefl;
		}
		Stk k = { &nss, cpu->tlbs, nsp, BIG_MASK(&nss), n };
		if (vm) {
			stk_push(cpu, &k, cpu->seg[GS].sel);
			stk_push(cpu, &k, cpu->seg[FS].sel);
			stk_push(cpu, &k, cpu->seg[DS].sel);
			stk_push(cpu, &k, cpu->seg[ES].sel);
		}
		stk_push(cpu, &k, oldss);
		stk_push(cpu, &k, oldsp);
		stk_push(cpu, &k, fl);
		push_cs_ip(cpu, &k, oldcs, ret);
		if (haserr) stk_push(cpu, &k, errcode);
		cpu->fl &= ~F_VM;
		if (vm) {
			static const u8 ds4[4] = { DS, ES, FS, GS };
			for (i = 0; i < 4; i++) {
				if (STRICT) { Seg *q = &cpu->seg[ds4[i]]; q->sel = q->base = q->limit = q->attr = 0; seg_tops(cpu, q); }
				else seg_load(cpu, ds4[i], 0);
			}
		}
		cpu->r[SP].d = nsp;
		sp_set(cpu, k.sp, k.mask);
		cpu->seg[SS] = nss;
		seg_loaded(cpu, SS);
		cs_load(cpu, (ncs & 0xfffc) | dpl, c);
		if (vm) mode_changed(cpu);
	} else {
		Stk k = stk_cur(cpu, n);
		stk_push(cpu, &k, fl);
		push_cs_ip(cpu, &k, oldcs, ret);
		if (haserr) stk_push(cpu, &k, errcode);
		sp_set(cpu, k.sp, k.mask);
		cs_load(cpu, (ncs & 0xfffc) | cpl, c);
	}
	cpu->fl &= ~(F_TF | F_RF | F_NT);
	if (!(ty & 1)) cpu->fl &= ~F_IF;
	cpu->next_ip = nip;
}

/* An exception has been raised (excno, excerr): deliver it, turn a fault during that into the second fault's own
 * vector or #DF as the 386 does, and shut down (here: reset) after a third. */
static int fault_class(int v) { return v == X_PF ? 2 : (v == X_DE || (v >= X_TS && v <= X_GP)) ? 1 : 0; }
COLD void exception(CPUI386 *cpu)
{
	if (LIKELY(deliver_quick(cpu, cpu->excno, 0, HAS_ERRCODE(cpu->excno), cpu->excerr))) return;
	jmp_buf jb, *up = cpu->jb;
	volatile int vec = cpu->excno;
	volatile u32 err = cpu->excerr;
	cpu->jb = &jb;
	if (setjmp(jb)) {
		int c1 = fault_class(vec), c2 = fault_class(cpu->excno);
		if (vec == X_DF) {
			fprintf(stderr, "vnb386: triple fault at %04x:%08x, reset\n", (unsigned)cpu->seg[CS].sel, (unsigned)cpu->next_ip);
			cpu->jb = up;
			cpui386_reset(cpu);
			return;
		}
		if ((c1 == 1 && c2 == 1) || (c1 == 2 && c2 >= 1)) { vec = X_DF; err = 0; }
		else { vec = cpu->excno; err = cpu->excerr; }
	}
	deliver(cpu, vec, 0, HAS_ERRCODE(vec), err);
	cpu->jb = up;
}

NOINL void io_check(CPUI386 *cpu, u32 port, int n)
{
	if (LIKELY(!(cpu->cr0 & CR0_PE) || (cpu->cpl <= IOPL_() && !(cpu->fl & F_VM)))) return;
	Seg *tr = &cpu->seg[TR];
	if (tr->limit >= 103) {
		u32 at = lin_rd(cpu, cpu->tlbs, tr->base + 102, 2) + port / 8;
		if (at < tr->limit && !((lin_rd(cpu, cpu->tlbs, tr->base + at, 2) >> (port & 7)) & ((1u << n) - 1))) return;
	}
	GP0();
}

/* --------------------------------------------------------- operand access */
#define R32(i) (cpu->r[i].d)
#define R16(i) (cpu->r[i].w)
#define R8(i)  (((u8 *)cpu)[(((i) & 3) << 2) | (((i) >> 2) & 1)])	/* AL CL DL BL AH CH DH BH */

/* Address of a modrm memory operand. The address size (0 or 32) is part of the case number, so 16- and 32-bit
 * addressing cost the same single jump. */
INLINE u32 ea(CPUI386 *cpu, const u8 **ppc, u32 m, Seg **ps)
{
	const u8 *pc = *ppc;
	Seg *s = cpu->segD;
	u32 a, x;
	switch (((m >> 3) & 0x18) | (m & 7) | cpu->asz) {
#define A16(k, sum, sg)								\
	case k:	     a = (u16)(sum); s = sg; break;				\
	case k + 8:  a = (u16)((sum) + (s8)pc[0]); s = sg; pc += 1; break;	\
	case k + 16: a = (u16)((sum) + LD16(pc)); s = sg; pc += 2; break;
	A16(0, R32(BX) + R32(SI), cpu->segD)
	A16(1, R32(BX) + R32(DI), cpu->segD)
	A16(2, R32(BP) + R32(SI), cpu->segS)
	A16(3, R32(BP) + R32(DI), cpu->segS)
	A16(4, R32(SI), cpu->segD)
	A16(5, R32(DI), cpu->segD)
	A16(7, R32(BX), cpu->segD)
	case 6:	     a = LD16(pc); pc += 2; break;
	case 6 + 8:  a = (u16)(R32(BP) + (s8)pc[0]); s = cpu->segS; pc += 1; break;
	case 6 + 16: a = (u16)(R32(BP) + LD16(pc)); s = cpu->segS; pc += 2; break;
	case 32: case 33: case 34: case 35: case 38: case 39:
		a = R32(m & 7); break;
	case 40: case 41: case 42: case 43: case 46: case 47:
		a = R32(m & 7) + (s8)pc[0]; pc += 1; break;
	case 48: case 49: case 50: case 51: case 54: case 55:
		a = R32(m & 7) + LD32(pc); pc += 4; break;
	case 37: a = LD32(pc); pc += 4; break;
	case 45: a = R32(BP) + (s8)pc[0]; s = cpu->segS; pc += 1; break;
	case 53: a = R32(BP) + LD32(pc); s = cpu->segS; pc += 4; break;
	case 36: case 44: case 52:
		x = *pc++;
		if ((x & 7) == 5 && m < 0x40) { a = LD32(pc); pc += 4; }
		else {
			a = R32(x & 7);
			if ((x & 6) == 4) s = cpu->segS;	/* ESP, EBP */
		}
		if ((x & 0x38) != 0x20) a += R32((x >> 3) & 7) << (x >> 6);
		if (m >= 0x80) { a += LD32(pc); pc += 4; }
		else if (m >= 0x40) a += (s8)*pc++;
		break;
	default: __builtin_unreachable();
	}
	*ppc = pc;
	*ps = s;
	return a;
}
/* These return two things in registers: the value (or pointer) and the pc after the address bytes. A struct would go
 * through memory on 32-bit ARM, a 64-bit integer does not. */
#if UINTPTR_MAX == 0xffffffffu
typedef uint64_t RetV, RetP;
#define RET_V(v, p)	((uint64_t)(uint32_t)(p) << 32 | (u32)(v))
#define RET_P(h, p)	((uint64_t)(uint32_t)(p) << 32 | (uint32_t)(h))
#define VAL_(r)		((u32)(r))
#define PTR_(r)		((void *)(uint32_t)(r))
#define PC_(r)		((const u8 *)(uint32_t)((r) >> 32))
#else
typedef struct { u32 v; const u8 *p; } RetV;
typedef struct { void *h; const u8 *p; } RetP;
#define RET_V(v, p)	((RetV){ v, p })
#define RET_P(h, p)	((RetP){ h, p })
#define VAL_(r)		((r).v)
#define PTR_(r)		((r).h)
#define PC_(r)		((r).p)
#endif
/* The slow halves are tail calls (hence one for each, with four arguments), so that the fast ones save few registers */
#define LD8(p) (*(const u8 *)(p))
#define E_FN_R(n) NOINL RetV e_rds##n(CPUI386 *cpu, const u8 *pc, Seg *s, u32 a) { u32 v = rd_slow(cpu, s, a, n / 8); return RET_V(v, pc); }	\
	NOINL VNB386_HOT RetV e_rd##n(CPUI386 *cpu, const u8 *pc, u32 m) {			\
		Seg *s;											\
		u32 a = ea(cpu, &pc, m, &s);								\
		FAST(s, a, n / 8, rtop, rtag) { u32 v = LD##n(TLB_HOST(e, la)); return RET_V(v, pc); }	\
		return e_rds##n(cpu, pc, s, a);							\
	}
#define E_FN_P(nm, n, rd) NOINL RetP e_##nm##s##n(CPUI386 *cpu, const u8 *pc, Seg *s, u32 a) { void *h = rw_slow(cpu, s, a, n / 8, rd); return RET_P(h, pc); }	\
	NOINL VNB386_HOT RetP e_##nm##n(CPUI386 *cpu, const u8 *pc, u32 m) {		\
		Seg *s;											\
		u32 a = ea(cpu, &pc, m, &s);								\
		FAST(s, a, n / 8, wtop, wtag) return RET_P(TLB_HOST(e, la), pc);			\
		return e_##nm##s##n(cpu, pc, s, a);					\
	}
E_FN_R(8) E_FN_R(16) E_FN_R(32)
E_FN_P(rw, 8, 1) E_FN_P(rw, 16, 1) E_FN_P(rw, 32, 1)
E_FN_P(wr, 8, 0) E_FN_P(wr, 16, 0) E_FN_P(wr, 32, 0)
NOINL VNB386_HOT RetV e_ea(CPUI386 *cpu, const u8 *pc, u32 m, Seg **ps) { u32 a = ea(cpu, &pc, m, ps); return RET_V(a, pc); }

/* ------------------------------------------------------------- arithmetic */
enum { ADD, OR, ADC, SBB, AND, SUB, XOR, CMP };
INLINE u32 sx(int sz, u32 v) { return sz == 8 ? (u32)(s8)v : sz == 16 ? (u32)(s16)v : v; }

/* a, b zero-extended; op and sz are constants at every call. a ^ b ^ r holds the carry into each bit. */
INLINE u32 alu(CPUI386 *cpu, int op, int sz, u32 a, u32 b)
{
	u32 r;
	switch (op) {
	case ADD: r = a + b; break;
	case ADC: r = a + b + CF_(); break;
	case SBB: r = a - b - CF_(); break;
	case OR:  r = a | b; break;
	case AND: r = a & b; break;
	case XOR: r = a ^ b; break;
	default:  r = a - b; break;
	}
	cpu->res = sx(sz, r);
	if (op == OR || op == AND || op == XOR) cpu->aux = 0;
	else {
		u32 x = a ^ b ^ r;
		if (sz < 32) cpu->aux = x << (31 - sz) | (x & 0x10);
		else {
			u32 c = op == ADD || op == ADC ? (a & b) | ((a | b) & ~r) : (~a & b) | ((~a | b) & r);
			cpu->aux = (c & 0xc0000000u) | (x & 0x10);
		}
	}
	return r;
}
INLINE u32 alu_sel(CPUI386 *cpu, u32 op, int sz, u32 a, u32 b)
{
	switch (op & 7) {
	case ADD: return alu(cpu, ADD, sz, a, b);
	case OR:  return alu(cpu, OR, sz, a, b);
	case ADC: return alu(cpu, ADC, sz, a, b);
	case SBB: return alu(cpu, SBB, sz, a, b);
	case AND: return alu(cpu, AND, sz, a, b);
	case SUB: return alu(cpu, SUB, sz, a, b);
	case XOR: return alu(cpu, XOR, sz, a, b);
	default:  return alu(cpu, CMP, sz, a, b);
	}
}
INLINE u32 incdec(CPUI386 *cpu, int sz, u32 a, u32 d)	/* d = 1 or -1; CF stays */
{
	u32 r = a + d, c = CF_(), o = sx(sz, r) == (d == 1 ? sx(sz, 1u << (sz - 1)) : (1u << (sz - 1)) - 1);
	cpu->res = sx(sz, r);
	cpu->aux = c << 31 | (c ^ o) << 30 | ((a ^ r) & 0x10);
	return r;
}
INLINE void set_szp(CPUI386 *cpu, int sz, u32 r, u32 cf, u32 of)
{
	cpu->res = sx(sz, r);
	cpu->aux = cf << 31 | (cf ^ of) << 30;
}
/* Rotate and shift group; n = count, already & 31 and not 0; a zero-extended */
INLINE u32 shift(CPUI386 *cpu, u32 op, int sz, u32 a, u32 n)
{
	const u32 top = sz - 1;
	u32 r, c, k;
	switch (op & 7) {
	case 0:			/* ROL */
		k = n & top;
		r = k ? a << k | a >> (sz - k) : a;
		c = r & 1;
		set_cf_of(cpu, c, ((r >> top) & 1) ^ c);
		return r;
	case 1:			/* ROR */
		k = n & top;
		r = k ? a >> k | a << (sz - k) : a;
		c = (r >> top) & 1;
		set_cf_of(cpu, c, c ^ ((r >> (top - 1)) & 1));
		return r;
	case 2:			/* RCL */
		k = sz == 32 ? n : n % (sz + 1);
		if (!k) return a;
		c = (a >> (sz - k)) & 1;
		r = a << k | CF_() << (k - 1) | (k > 1 ? a >> (sz + 1 - k) : 0);
		if (sz == 32 && k == 32) r = 0;	/* cannot happen: n < 32 */
		set_cf_of(cpu, c, ((r >> top) & 1) ^ c);
		return r;
	case 3:			/* RCR */
		k = sz == 32 ? n : n % (sz + 1);
		if (!k) return a;
		c = (a >> (k - 1)) & 1;
		r = (k < 32 ? a >> k : 0) | CF_() << (sz - k) | (k > 1 ? a << (sz + 1 - k) : 0);
		set_cf_of(cpu, c, ((r >> top) ^ (r >> (top - 1))) & 1);
		return r;
	case 4: case 6:		/* SHL */
		r = a << n;
		c = sz == 32 ? (a >> (32 - n)) & 1 : (r >> sz) & 1;
		set_szp(cpu, sz, r, c, ((r >> top) & 1) ^ c);
		return r;
	case 5:			/* SHR */
		r = a >> n;
		set_szp(cpu, sz, r, (a >> (n - 1)) & 1, (a >> top) & 1);
		return r;
	default: {		/* SAR */
		s32 v = sx(sz, a);
		r = v >> n;
		set_szp(cpu, sz, r, (v >> (n - 1)) & 1, 0);
		return r; }
	}
}
NOINL u32 shift8(CPUI386 *cpu, u32 op, u32 a, u32 n)  { return shift(cpu, op, 8, a, n); }
NOINL u32 shift16(CPUI386 *cpu, u32 op, u32 a, u32 n) { return shift(cpu, op, 16, a, n); }
NOINL u32 shift32(CPUI386 *cpu, u32 op, u32 a, u32 n) { return shift(cpu, op, 32, a, n); }

/* SHLD / SHRD, count 1..31. 16 bits: a count above 16 goes on with the operands exchanged, as the reference does. */
static u32 shd(CPUI386 *cpu, int right, int sz, u32 a, u32 b, u32 n)
{
	u32 r, c, was = a;
	if (n > (u32)sz) { u32 t = a; a = b; b = t; n -= sz; if (right) was = a; }
	if (right) {
		c = (a >> (n - 1)) & 1;
		r = (n < 32 ? a >> n : 0) | b << (sz - n);
	} else {
		c = (a >> (sz - n)) & 1;
		r = (n < 32 ? a << n : 0) | b >> (sz - n);
	}
	set_szp(cpu, sz, r, c, ((was ^ r) >> (sz - 1)) & 1);
	return r;
}
static u32 imul32(CPUI386 *cpu, u32 a, u32 b, u32 *hi)
{
	int64_t p = (int64_t)(s32)a * (s32)b;
	u32 lo = (u32)p, h = (u32)((uint64_t)p >> 32), c = h != (u32)((s32)lo >> 31);
	set_szp(cpu, 32, lo, c, c);
	if (hi) *hi = h;
	return lo;
}
static u32 imul16(CPUI386 *cpu, u32 a, u32 b)
{
	u32 p = (u32)((s32)(s16)a * (s32)(s16)b), c = p != (u32)(s16)p;
	set_szp(cpu, 32, p, c, c);
	return p;
}
/* F6/F7 /4../7 on the accumulator */
NOINL void muldiv8(CPUI386 *cpu, u32 op, u32 b)
{
	u32 ax = R16(AX), p, c;
	switch (op) {
	case 4: p = (ax & 0xff) * b; c = p > 0xff; set_szp(cpu, 16, p, c, c); R16(AX) = p; return;
	case 5: p = (u32)((s32)(s8)ax * (s32)(s8)b); c = p != (u32)(s8)p; set_szp(cpu, 16, p, c, c); R16(AX) = p; return;
	case 6:
		if (!b || ax / b > 0xff) raise_(cpu, X_DE, 0);
		if (ax == 5 && b == 2) set_zf(cpu, 1);		/* the reference's answer to a CPU detection trick */
		R16(AX) = ax / b | (ax % b) << 8;
		return;
	default: {
		s32 n = (s16)ax, d = (s8)b;
		if (!d) raise_(cpu, X_DE, 0);
		s32 q = n / d;
		if (q != (s8)q) raise_(cpu, X_DE, 0);
		R16(AX) = (q & 0xff) | (u32)(n % d) << 8; }
	}
}
NOINL void muldiv16(CPUI386 *cpu, u32 op, u32 b)
{
	u32 n = R16(AX) | (u32)R16(DX) << 16, p, c;
	switch (op) {
	case 4: p = R16(AX) * b; c = p > 0xffff; set_szp(cpu, 32, p, c, c); R16(AX) = p; R16(DX) = p >> 16; return;
	case 5: p = imul16(cpu, R16(AX), b); R16(AX) = p; R16(DX) = p >> 16; return;
	case 6:
		if (!b || n / b > 0xffff) raise_(cpu, X_DE, 0);
		if (n == 0x5555 && b == 2) set_zf(cpu, 0);
		R16(AX) = n / b;
		R16(DX) = n % b;
		return;
	default: {
		s32 d = (s16)b;
		if (!d || (n == 0x80000000u && d == -1)) raise_(cpu, X_DE, 0);
		s32 q = (s32)n / d;
		if (q != (s16)q) raise_(cpu, X_DE, 0);
		R16(AX) = q;
		R16(DX) = (s32)n % d; }
	}
}
NOINL void muldiv32(CPUI386 *cpu, u32 op, u32 b)
{
	u32 lo = R32(AX), hi = R32(DX), c;
	uint64_t n = (uint64_t)hi << 32 | lo;
	switch (op) {
	case 4: n = (uint64_t)lo * b; c = (n >> 32) != 0; set_szp(cpu, 32, (u32)n, c, c); R32(AX) = (u32)n; R32(DX) = n >> 32; return;
	case 5: R32(AX) = imul32(cpu, lo, b, &hi); R32(DX) = hi; return;
	case 6:
		if (hi >= b) raise_(cpu, X_DE, 0);	/* also b == 0 */
		if (!hi) { R32(AX) = lo / b; R32(DX) = lo % b; }
		else { R32(AX) = (u32)(n / b); R32(DX) = (u32)(n % b); }
		return;
	default: {
		s32 d = (s32)b;
		if (!d || (n == 0x8000000000000000ull && d == -1)) raise_(cpu, X_DE, 0);
		if (hi == (u32)((s32)lo >> 31) && !(lo == 0x80000000u && d == -1)) {
			R32(AX) = (s32)lo / d;
			R32(DX) = (s32)lo % d;
			return;
		}
		int64_t q = (int64_t)n / d;
		if (q != (s32)q) raise_(cpu, X_DE, 0);
		R32(AX) = (u32)q;
		R32(DX) = (u32)((int64_t)n % d); }
	}
}
/* DAA DAS AAA AAS (27 2F 37 3F) */
COLD void bcd(CPUI386 *cpu, u32 op)
{
	u32 al = R8(AX), f = get_arith(cpu), cf = f & 1, af = (al & 15) > 9 || (f & F_AF), r = al;
	if (op < 0x30) {
		int sg = op == 0x27 ? 1 : -1;
		u32 c = 0;
		if (af) { r = al + 6 * sg; c = cf || r > 0xff; }
		if (al > 0x99 || cf) { r += 0x60 * sg; c = 1; }
		R8(AX) = r;
		set_szp(cpu, 8, r, c, 0);
		if (af) cpu->aux |= F_AF;
		return;
	}
	if (af) {
		if (op == 0x37) R16(AX) += 0x106;
		else { R16(AX) -= 6; R8(4) -= 1; }
	}
	R8(AX) &= 15;
	set_arith(cpu, (f & ~(F_AF | F_CF)) | (af ? F_AF | F_CF : 0));
}

/* ---------------------------------------------------- string instructions
 * REP forms work in runs that stay inside one page on both sides (and before the 64 KB wrap with 16-bit addresses):
 * one translation per run, then a host loop. Registers are written back after each run, so a fault in the next one
 * restarts at the right element. */
#define AMASK() (cpu->asz ? 0xffffffffu : 0xffffu)
INLINE void idx_set(CPUI386 *cpu, int r, u32 v) { if (cpu->asz) R32(r) = v; else R16(r) = v; }
/* how many elements from offset off (linear la) fit in the page, going up or down; 0: the first one crosses */
INLINE u32 run_len(CPUI386 *cpu, u32 off, u32 la, int n, int down)
{
	u32 k, w;
	if (down) {
		k = (la & 4095) + n <= 4096 ? (la & 4095) / n + 1 : 0;
		w = off / n + 1;
	} else {
		k = (4096 - (la & 4095)) / n;
		w = cpu->asz ? k : (0x10000 - off + n - 1) / n;
	}
	return k < w ? k : w;
}
typedef struct { u8 *h; u32 pa; u32 cnt; u32 la; } Run;	/* h = NULL: device or nothing there, use pa */
/* Translate the start of a run of at most max elements; cnt = 0 if this element has to go through rd/wr_slow */
NOINL Run run_get(CPUI386 *cpu, Seg *s, u32 off, int n, int down, int wr, u32 max)
{
	Run r;
	u32 la = r.la = s->base + off;
	r.h = NULL;
	r.pa = 0;
	r.cnt = run_len(cpu, off, la, n, down);
	if (r.cnt > max) r.cnt = max;
	if (r.cnt == 0) return r;
	if (off + (n - 1) >= (wr ? s->wtop : s->rtop)) { seg_check(cpu, s, off, n, wr); r.cnt = 1; }
	else if (STRICT && !down) {	/* stop the run where the limit does; the next element raises it */
		u32 room = ((wr ? s->wtop : s->rtop) - off) / n;
		if (r.cnt > room) r.cnt = room;
	}
	Tlb *e = tlb_get(cpu, cpu->tlb, la, wr);
	if (TLB_IO(e)) r.pa = TLB_PA(e, la);
	else r.h = TLB_HOST(e, la);
	return r;
}
INLINE u32 el_rd(const u8 *h, int n) { return n == 1 ? *h : n == 2 ? LD16(h) : LD32(h); }
INLINE void el_wr(u8 *h, u32 v, int n) { if (n == 1) *h = v; else if (n == 2) ST16(h, v); else ST32(h, v); }
#define DIRF()	 ((cpu->fl & F_DF) != 0)
#define COUNT()	 (cpu->r[CX].d & am)

/* Copy len bytes where a copy by elements, going up or down, gives the same. Words, aligned or not: newlib's memmove goes by
 * bytes when one side is not aligned or the blocks overlap. */
#ifdef VNB386_BIG_COPY		/* the platform's own way for long copies (on the RP2350: bursts past the cache into the PSRAM); */
void *VNB386_BIG_COPY(void *, const void *, size_t);	/* arguments and effect of memmove */
#endif
static VNB386_HOT void copy_up(u8 *d, const u8 *s, u32 len)
{
#ifdef VNB386_BIG_COPY
	if (len >= 264) { VNB386_BIG_COPY(d, s, len); return; }
#endif
	for (; len >= 16; len -= 16, d += 16, s += 16) {
		u32 a = LD32(s), b = LD32(s + 4), c = LD32(s + 8), e = LD32(s + 12);
		ST32(d, a); ST32(d + 4, b); ST32(d + 8, c); ST32(d + 12, e);
	}
	for (; len >= 4; len -= 4, d += 4, s += 4) ST32(d, LD32(s));
	while (len--) *d++ = *s++;
}
static VNB386_HOT void copy_down(u8 *d, const u8 *s, u32 len)
{
	for (; len >= 16; len -= 16) {
		const u8 *p = s + len;
		u8 *q = d + len;
		u32 a = LD32(p - 4), b = LD32(p - 8), c = LD32(p - 12), e = LD32(p - 16);
		ST32(q - 4, a); ST32(q - 8, b); ST32(q - 12, c); ST32(q - 16, e);
	}
	for (; len >= 4; len -= 4) ST32(d + len - 4, LD32(s + len - 4));
	while (len--) d[len] = s[len];
}
/* A REP MOVS that is inside one page of RAM on both sides, as small copies are; going up or down. False: nothing done */
NOINL VNB386_HOT bool movs_quick(CPUI386 *cpu, int n)
{
	const u32 am = AMASK(), si = R32(SI) & am, di = R32(DI) & am;
	const int down = DIRF();
	const Seg *ss = cpu->segD, *ds = &cpu->seg[ES];
	u32 len = COUNT();
	if (len - 1 >= 4096) return false;
	len *= n;
	const u32 back = down ? len - n : 0, so = si - back, dof = di - back;	/* the lowest addresses */
	if (si < back || di < back || so + (len - 1) > am || dof + (len - 1) > am) return false;
	if (so + (len - 1) >= ss->rtop || dof + (len - 1) >= ds->wtop || (STRICT && (so + (len - 1) < so || dof + (len - 1) < dof))) return false;
	const u32 ls = ss->base + so, ld = ds->base + dof;
	const Tlb *es = &cpu->tlb[(ls >> 12) & (TLB_N - 1)], *ed = &cpu->tlb[(ld >> 12) & (TLB_N - 1)];
	if (es->rtag != PN(ls) || ed->wtag != PN(ld) || (ls & 4095) + len > 4096 || (ld & 4095) + len > 4096) return false;
	u8 *hs = TLB_HOST(es, ls), *hd = TLB_HOST(ed, ld);
	if ((uintptr_t)(down ? hs - hd : hd - hs) < len) return false;		/* overlaps so that the order of the copy shows */
	if (down) copy_down(hd, hs, len); else copy_up(hd, hs, len);
	idx_set(cpu, SI, down ? si - len : si + len);
	idx_set(cpu, DI, down ? di - len : di + len);
	idx_set(cpu, CX, 0);
	return true;
}
INLINE void movs(CPUI386 *cpu, int n)
{
	const u32 am = AMASK();
	const int down = DIRF(), st = down ? -n : n;
	Seg *ss = cpu->segD, *ds = &cpu->seg[ES];
	u32 si = R32(SI) & am, di = R32(DI) & am;
	if (!cpu->rep) {
		u32 v = n == 1 ? rd8(cpu, ss, si) : n == 2 ? rd16(cpu, ss, si) : rd32(cpu, ss, si);
		void *h = rw_ptr(cpu, ds, di, n, 0);
		el_wr(h, v, n);
		COMMIT(h, n);
		idx_set(cpu, SI, si + st);
		idx_set(cpu, DI, di + st);
		return;
	}
	if (LIKELY(movs_quick(cpu, n))) return;
	for (u32 cx; (cx = COUNT()) != 0;) {
		Run a = run_get(cpu, ss, si, n, down, 0, cx);
		Run b = a.cnt ? run_get(cpu, ds, di, n, down, 1, a.cnt) : a;
		u32 k = b.cnt, i;
		if (!k) {
			wr_slow(cpu, ds, di, rd_slow(cpu, ss, si, n), n);
			k = 1;
		} else if (a.h && b.h) {
			if (!down && (uintptr_t)(b.h - a.h) >= (uintptr_t)k * n) copy_up(b.h, a.h, k * n);
			else for (i = 0; i < k; i++, a.h += st, b.h += st) el_wr(b.h, el_rd(a.h, n), n);
		} else if (a.h && !down && b.pa <= 0xbffff && b.pa >= 0xa0000 && cpu->cb.iomem_write_string &&
			   cpu->cb.iomem_write_string(cpu->cb.iomem, b.pa, a.h, k * n)) {
			/* taken whole */
		} else for (i = 0; i < k; i++, a.pa += st, b.pa += st) {
			u32 v;
			if (a.h) { v = el_rd(a.h, n); a.h += st; } else v = phys_rd(cpu, a.pa, n);
			if (b.h) { el_wr(b.h, v, n); b.h += st; } else phys_wr(cpu, b.pa, v, n);
		}
		si = (si + k * st) & am;
		di = (di + k * st) & am;
		idx_set(cpu, SI, si);
		idx_set(cpu, DI, di);
		idx_set(cpu, CX, cx - k);
	}
}
INLINE void stos(CPUI386 *cpu, int n)
{
	const u32 am = AMASK(), v = R32(AX);
	const int down = DIRF(), st = down ? -n : n;
	Seg *ds = &cpu->seg[ES];
	u32 di = R32(DI) & am;
	if (!cpu->rep) {
		void *h = rw_ptr(cpu, ds, di, n, 0);
		el_wr(h, v, n);
		COMMIT(h, n);
		idx_set(cpu, DI, di + st);
		return;
	}
	for (u32 cx; (cx = COUNT()) != 0;) {
		Run b = run_get(cpu, ds, di, n, down, 1, cx);
		u32 k = b.cnt, i;
		if (!k) { wr_slow(cpu, ds, di, v, n); k = 1; }
		else if (b.h) {
			/* bytes, or words whose bytes are all the same (mostly 0): one fill, which a platform may do in bursts */
			if (!down && (n == 1 || (k >= 64 && (n == 2 ? (u16)v == (v & 0xff) * 0x101u : v == (v & 0xff) * 0x1010101u)))) memset(b.h, v, k * n);
			else for (i = 0; i < k; i++, b.h += st) el_wr(b.h, v, n);
		} else for (i = 0; i < k; i++, b.pa += st) phys_wr(cpu, b.pa, n == 1 ? (u8)v : n == 2 ? (u16)v : v, n);
		di = (di + k * st) & am;
		idx_set(cpu, DI, di);
		idx_set(cpu, CX, cx - k);
	}
}
INLINE void lods(CPUI386 *cpu, int n)
{
	const u32 am = AMASK();
	const int st = DIRF() ? -n : n;
	u32 si = R32(SI) & am, cx = cpu->rep ? COUNT() : 1, v;
	while (cx) {
		v = n == 1 ? rd8(cpu, cpu->segD, si) : n == 2 ? rd16(cpu, cpu->segD, si) : rd32(cpu, cpu->segD, si);
		if (n == 1) R8(AX) = v; else if (n == 2) R16(AX) = v; else R32(AX) = v;
		si = (si + st) & am;
		idx_set(cpu, SI, si);
		cx--;
		if (cpu->rep) idx_set(cpu, CX, cx);
	}
}
/* CMPS (cmps = 1) and SCAS */
INLINE void cmpscas(CPUI386 *cpu, int n, int cmps)
{
	const u32 am = AMASK();
	const int down = DIRF(), st = down ? -n : n;
	Seg *ss = cpu->segD, *ds = &cpu->seg[ES];
	u32 si = R32(SI) & am, di = R32(DI) & am;
	u32 x = n == 1 ? R8(AX) : n == 2 ? R16(AX) : R32(AX), y = 0, k, i;
	const int sz = n * 8;
	if (!cpu->rep) {
		if (cmps) x = n == 1 ? rd8(cpu, ss, si) : n == 2 ? rd16(cpu, ss, si) : rd32(cpu, ss, si);
		y = n == 1 ? rd8(cpu, ds, di) : n == 2 ? rd16(cpu, ds, di) : rd32(cpu, ds, di);
		if (cmps) idx_set(cpu, SI, si + st);
		idx_set(cpu, DI, di + st);
		alu(cpu, CMP, sz, x, y);
		return;
	}
	const u32 until = cpu->rep == 2;		/* stop when (x == y) == until */
	for (u32 cx; (cx = COUNT()) != 0;) {
		Run a = { 0 }, b;
		if (cmps) a = run_get(cpu, ss, si, n, down, 0, cx);
		if (cmps && !a.cnt) b = a; else b = run_get(cpu, ds, di, n, down, 0, cmps ? a.cnt : cx);
		if (b.cnt && b.h && (!cmps || a.h)) {
			k = b.cnt;
			for (i = 0; i < k;) {
				if (cmps) { x = el_rd(a.h, n); a.h += st; }
				y = el_rd(b.h, n);
				b.h += st;
				i++;
				if ((x == y) == until) break;
			}
		} else {
			if (cmps) x = rd_slow(cpu, ss, si, n);
			y = rd_slow(cpu, ds, di, n);
			i = 1;
		}
		alu(cpu, CMP, sz, x, y);
		if (cmps) { si = (si + i * st) & am; idx_set(cpu, SI, si); }
		di = (di + i * st) & am;
		idx_set(cpu, DI, di);
		idx_set(cpu, CX, cx - i);
		if ((x == y) == until) break;
	}
}
static u32 io_in(CPUI386 *cpu, u32 port, int n)
{
	if (n == 1) return cpu->cb.io_read8(cpu->cb.io, port);
	if (n == 2) return cpu->cb.io_read16(cpu->cb.io, port);
	return cpu->cb.io_read32(cpu->cb.io, port);
}
static void io_out(CPUI386 *cpu, u32 port, u32 v, int n)
{
	if (n == 1) cpu->cb.io_write8(cpu->cb.io, port, v);
	else if (n == 2) cpu->cb.io_write16(cpu->cb.io, port, v);
	else cpu->cb.io_write32(cpu->cb.io, port, v);
}
NOINL void ins(CPUI386 *cpu, int n)
{
	const u32 am = AMASK(), port = R16(DX);
	const int down = DIRF(), st = down ? -n : n;
	Seg *ds = &cpu->seg[ES];
	u32 di = R32(DI) & am;
	io_check(cpu, port, n);
	if (cpu->rep == 2) UD();
	if (!cpu->rep) {
		void *h = rw_slow(cpu, ds, di, n, 0);
		el_wr(h, io_in(cpu, port, n), n);
		COMMIT(h, n);
		idx_set(cpu, DI, di + st);
		return;
	}
	for (u32 cx; (cx = COUNT()) != 0;) {
		Run b = run_get(cpu, ds, di, n, down, 1, cx);
		u32 k = b.cnt, i;
		int got;
		if (!k) {
			void *h = rw_slow(cpu, ds, di, n, 0);
			el_wr(h, io_in(cpu, port, n), n);
			COMMIT(h, n);
			k = 1;
		} else if (b.h && !down && cpu->cb.io_read_string &&
			   (got = cpu->cb.io_read_string(cpu->cb.io, port, b.h, n, k)) > 0) k = got;
		else for (i = 0; i < k; i++, b.pa += st) {
			u32 v = io_in(cpu, port, n);
			if (b.h) { el_wr(b.h, v, n); b.h += st; } else phys_wr(cpu, b.pa, v, n);
		}
		di = (di + k * st) & am;
		idx_set(cpu, DI, di);
		idx_set(cpu, CX, cx - k);
	}
}
NOINL void outs(CPUI386 *cpu, int n)
{
	const u32 am = AMASK(), port = R16(DX);
	const int down = DIRF(), st = down ? -n : n;
	Seg *ss = cpu->segD;
	u32 si = R32(SI) & am;
	io_check(cpu, port, n);
	if (cpu->rep == 2) UD();
	if (!cpu->rep) {
		io_out(cpu, port, rd_slow(cpu, ss, si, n), n);
		idx_set(cpu, SI, si + st);
		return;
	}
	for (u32 cx; (cx = COUNT()) != 0;) {
		Run a = run_get(cpu, ss, si, n, down, 0, cx);
		u32 k = a.cnt, i;
		int done;
		if (!k) { io_out(cpu, port, rd_slow(cpu, ss, si, n), n); k = 1; }
		else if (a.h && !down && cpu->cb.io_write_string &&
			 (done = cpu->cb.io_write_string(cpu->cb.io, port, a.h, n, k)) > 0) k = done;
		else for (i = 0; i < k; i++, a.pa += st) {
			if (a.h) { io_out(cpu, port, el_rd(a.h, n), n); a.h += st; }
			else io_out(cpu, port, phys_rd(cpu, a.pa, n), n);
		}
		si = (si + k * st) & am;
		idx_set(cpu, SI, si);
		idx_set(cpu, CX, cx - k);
	}
}
NOINL void movs1(CPUI386 *cpu) { movs(cpu, 1); }
NOINL void movs2(CPUI386 *cpu) { movs(cpu, 2); }
NOINL void movs4(CPUI386 *cpu) { movs(cpu, 4); }
NOINL void stos1(CPUI386 *cpu) { stos(cpu, 1); }
NOINL void stos2(CPUI386 *cpu) { stos(cpu, 2); }
NOINL void stos4(CPUI386 *cpu) { stos(cpu, 4); }
NOINL void lods1(CPUI386 *cpu) { lods(cpu, 1); }
NOINL void lods2(CPUI386 *cpu) { lods(cpu, 2); }
NOINL void lods4(CPUI386 *cpu) { lods(cpu, 4); }
NOINL void cmps1(CPUI386 *cpu) { cmpscas(cpu, 1, 1); }
NOINL void cmps2(CPUI386 *cpu) { cmpscas(cpu, 2, 1); }
NOINL void cmps4(CPUI386 *cpu) { cmpscas(cpu, 4, 1); }
NOINL void scas1(CPUI386 *cpu) { cmpscas(cpu, 1, 0); }
NOINL void scas2(CPUI386 *cpu) { cmpscas(cpu, 2, 0); }
NOINL void scas4(CPUI386 *cpu) { cmpscas(cpu, 4, 0); }

/* ------------------------------------------------- rarer whole instructions */
NOINL void pusha_slow(CPUI386 *cpu, int n);
NOINL void pusha(CPUI386 *cpu, int n)
{
	u8 *h = frame(cpu, &cpu->seg[SS], cpu->tlb, R32(SP) - 8 * n, cpu->spm, 8 * n, 1);
	if (LIKELY(h != NULL)) {
		if (n == 4) {
			ST32(h, R32(DI)); ST32(h + 4, R32(SI)); ST32(h + 8, R32(BP)); ST32(h + 12, R32(SP));
			ST32(h + 16, R32(BX)); ST32(h + 20, R32(DX)); ST32(h + 24, R32(CX)); ST32(h + 28, R32(AX));
		} else for (int i = 7; i >= 0; i--, h += 2) ST16(h, R32(i));
		sp_set(cpu, R32(SP) - 8 * n, cpu->spm);
		return;
	}
	pusha_slow(cpu, n);
}
NOINL void pusha_slow(CPUI386 *cpu, int n)
{
	Stk k = stk_cur(cpu, n);
	k.t = cpu->tlb;
	for (int i = 1; i <= 8; i++) rw_slow(cpu, k.s, (k.sp - i * n) & k.mask, n, 0);	/* all slots or none */
	for (int i = 0; i < 8; i++) stk_push(cpu, &k, R32(i));
	sp_set(cpu, k.sp, k.mask);
}
NOINL void popa_slow(CPUI386 *cpu, int n);
NOINL void popa(CPUI386 *cpu, int n)
{
	u8 *h = frame(cpu, &cpu->seg[SS], cpu->tlb, R32(SP), cpu->spm, 8 * n, 0);
	if (LIKELY(h != NULL)) {
		if (n == 4) {
			R32(DI) = LD32(h); R32(SI) = LD32(h + 4); R32(BP) = LD32(h + 8);
			R32(BX) = LD32(h + 16); R32(DX) = LD32(h + 20); R32(CX) = LD32(h + 24); R32(AX) = LD32(h + 28);
		} else for (int i = 7; i >= 0; i--, h += 2) if (i != SP) R16(i) = LD16(h);
		sp_set(cpu, R32(SP) + 8 * n, cpu->spm);
		return;
	}
	popa_slow(cpu, n);
}
NOINL void popa_slow(CPUI386 *cpu, int n)
{
	Stk k = stk_cur(cpu, n);
	u32 v[8];
	k.t = cpu->tlb;
	for (int i = 7; i >= 0; i--) v[i] = stk_pop(cpu, &k);
	for (int i = 7; i >= 0; i--) if (i != SP) { if (n == 2) R16(i) = v[i]; else R32(i) = v[i]; }
	sp_set(cpu, k.sp, k.mask);
}
NOINL void enter(CPUI386 *cpu, int n, u32 size, u32 level)
{
	if (!(level & 31) && n == 2) {
		u32 sp0 = R32(SP), m = cpu->spm, at = (sp0 - 2) & m;
		wr16(cpu, &cpu->seg[SS], at, R32(BP));
		R16(BP) = at;
		R32(SP) = (sp0 & ~m) | ((sp0 - 2 - size) & m);
		return;
	}
	Stk k = stk_cur(cpu, n);
	u32 bp = R32(BP), frame;
	k.t = cpu->tlb;
	stk_push(cpu, &k, bp);
	frame = (R32(SP) & ~k.mask) | (k.sp & k.mask);
	if (level &= 31) {
		while (--level) {
			bp -= n;
			stk_push(cpu, &k, mem_rd(cpu, k.t, k.s, bp & k.mask, n));
		}
		stk_push(cpu, &k, frame);
	}
	if (n == 2) R16(BP) = frame; else R32(BP) = frame;
	sp_set(cpu, k.sp - size, k.mask);
}
/* LAR, LSL (0F 02, 03), VERR, VERW (0F 00 /4 /5): true and *out when the selector is usable that way */
COLD bool sel_probe(CPUI386 *cpu, u32 op, u32 sel, u32 *out)
{
	Desc d;
	if (!PM_()) UD();
	if (!(sel & 0xfffc) || !desc_get(cpu, sel, &d)) return false;
	u32 a = D_ATTR(d), ty = a & 15;
	if (a & A_S) {
		if ((a & (A_CODE | A_CONF)) != (A_CODE | A_CONF) && (cpu->cpl > A_DPL(a) || (sel & 3) > A_DPL(a))) return false;
	} else {
		if (op >= 4 || !((op == 2 ? 0x1a3e : 0x0a0e) >> ty & 1)) return false;	/* types LAR / LSL accept */
		if (STRICT && (cpu->cpl > A_DPL(a) || (sel & 3) > A_DPL(a))) return false;
	}
	if (op == 2) *out = d.w2 & 0x00ffff00;
	else if (op == 3) *out = desc_limit(d);
	else if (op == 4) return !(a & A_CODE) || (a & A_RW);
	else return !(a & A_CODE) && (a & A_RW);
	return true;
}
COLD void cr_write(CPUI386 *cpu, u32 n, u32 v)
{
	u32 ch;
	switch (n) {
	case 0:
		/* ET is only remembered: on a 386DX it can be cleared, on an SX and a 486 it cannot, and programs tell them apart by that */
		ch = v ^ cpu->cr0;
		cpu->cr0 = v;
		if (ch & (CR0_PG | CR0_WP | CR0_PE)) tlb_flush(cpu);
		if (ch & CR0_PE) mode_changed(cpu);
		break;
	case 2: cpu->cr2 = v; break;
	case 3: cpu->cr3 = v; tlb_flush(cpu); break;
	case 4: break;
	default: UD();
	}
}
COLD void cpuid(CPUI386 *cpu)
{
	u32 leaf = R32(AX);
	R32(AX) = R32(BX) = R32(CX) = R32(DX) = 0;
	if (leaf == 0) { R32(AX) = 1; R32(BX) = 0x594e4954; R32(DX) = 0x20363833; R32(CX) = 0x20555043; }
	else if (leaf == 1) { R32(AX) = cpu->gen << 8; R32(DX) = 0x110; }
	else if (leaf == 0x80000001u) R32(CX) = 1;
}
/* LLDT, LTR or LMSW at CPL > 0: #GP(0), and the operand is not read. The reference translates its address first, so there a
 * page fault wins; STRICT gives the #GP at once, as the manual has it. */
COLD NORET void priv_operand(CPUI386 *cpu, const u8 *pc, u32 m)
{
	if (!STRICT && m < 0xc0) {
		Seg *s;
		u32 a = VAL_(e_ea(cpu, pc, m, &s));
		if (a + 1 >= s->rtop) seg_check(cpu, s, a, 2, 0);
		tlb_get(cpu, cpu->tlb, s->base + a, 0);
		tlb_get(cpu, cpu->tlb, s->base + a + 1, 0);
	}
	GP0();
}
/* INT n from inside the loop: next_ip is the return address. First what 16-bit Windows does by the million: protected mode, a
 * 286 gate to plain code of the same level. */
NOINL void soft_int_full(CPUI386 *cpu, u32 vec)
{
	if ((cpu->fl & F_VM) && IOPL_() < 3) GP0();
	deliver(cpu, vec, 1, 0, 0);
}
NOINL VNB386_HOT void soft_int(CPUI386 *cpu, u32 vec)
{
	u32 la = cpu->idt_base + vec * 8, w1, g2, c1, c2, sel, sp, k, fl;
	const u8 *h, *d;
	u8 *q;
	Tlb *e = &cpu->tlbs[(la >> 12) & (TLB_N - 1)];
	if (STRICT) goto full;
	fl = cpu->fl;
	if (!cpu->codek) {
		if (cpu->cr0 & CR0_PE) goto full;
		/* real mode: as deliver() */
		la = cpu->idt_base + vec * 4;
		w1 = lin_rd(cpu, cpu->tlbs, la, 4);
		sp = R32_(SP);
		k = cpu->spm;
		if (cpu->cpl || !(q = frame(cpu, &cpu->seg[SS], cpu->tlbs, sp - 6, k, 6, 1))) goto full;
		ST32(q, (cpu->next_ip & 0xffff) | cpu->seg[CS].sel << 16);
		ST16(q + 4, fl | get_arith(cpu));
		R32_(SP) = (sp & ~k) | ((sp - 6) & k);
		cs_put_real(cpu, w1 >> 16);
		cpu->fl = fl & ~(F_IF | F_TF);
		cpu->next_ip = w1 & 0xffff;
		cpu->trap = false;
		return;
	}
	if (UNLIKELY(vec * 8 + 7 > cpu->idt_limit || e->rtag != PN(la + 7))) goto full;
	h = TLB_HOST(e, la);
	g2 = LD32(h + 4);
	w1 = LD32(h);
	sel = w1 >> 16;
	if (((g2 >> 13) & 3) < cpu->cpl && (g2 & 0x1600) == 0x0600) {	/* not for this level: how the VMM catches INT 21h, 28h ... of */
		cpu->trap = false;						/* 16-bit programs (VMM\VMTRAP.ASM) */
		raise_(cpu, X_GP, vec * 8 | 2);
	}
	if (UNLIKELY((g2 & 0x8e00) != 0x8600 || DC(sel)->sel != sel)) goto full;
	d = DC(sel)->h;
	c1 = LD32(d);
	c2 = LD32(d + 4);
	if (UNLIKELY((c2 & 0xfc00) != cpu->codek)) goto full;
	sp = R32_(SP);
	k = cpu->spm;
	q = frame(cpu, &cpu->seg[SS], cpu->tlbs, sp - 6, k, 6, 1);
	if (UNLIKELY(!q)) goto full;
	ST32(q, (cpu->next_ip & 0xffff) | cpu->seg[CS].sel << 16);
	ST16(q + 4, fl | get_arith(cpu));
	R32_(SP) = (sp & ~k) | ((sp - 6) & k);
	cs_put(cpu, (sel & 0xfffc) | cpu->cpl, c1, c2);
	cpu->fl = fl & ~(F_TF | F_RF | F_NT | ((g2 & 0x100) ? 0 : F_IF));
	cpu->next_ip = w1 & 0xffff;
	cpu->trap = false;
	return;
full:
	soft_int_full(cpu, vec);
}
NOINL void popf(CPUI386 *cpu, int n)
{
	u32 of = get_flags(cpu), keep = F_VM | (n == 2 ? 0xffff0000u : 0), v;
	if ((of & F_VM) && IOPL_() < 3) GP0();
	if (cpu->cr0 & CR0_PE) {
		if (cpu->cpl > 0) keep |= F_IOPL;
		if (IOPL_() < cpu->cpl) keep |= F_IF;
	}
	{
		Seg *ss = &cpu->seg[SS];
		u32 at = R32(SP) & cpu->spm;
		v = n == 2 ? rd16(cpu, ss, at) : rd32(cpu, ss, at);
	}
	sp_set(cpu, R32(SP) + n, cpu->spm);
	set_flags(cpu, (of & keep) | (v & ~keep));
}

/* ----------------------------------------------------- instruction bytes
 * The loop runs on a host pointer inside the current code page. Only an instruction that starts in the last 15 bytes
 * of a page needs care: its length is worked out first, and if it really crosses, it is put together in fbuf. */
enum { L_M = 1, L_I1 = 2, L_IV = 4, L_I2 = 8, L_IA = 16, L_P = 32, L_G3 = 64, L_0F = 128 };
static const u8 len1[256] = {
#define ALUROW L_M, L_M, L_M, L_M, L_I1, L_IV, 0, 0
#define R8x(v) v, v, v, v, v, v, v, v
	ALUROW, L_M, L_M, L_M, L_M, L_I1, L_IV, 0, L_0F,
	ALUROW, ALUROW,
	L_M, L_M, L_M, L_M, L_I1, L_IV, L_P, 0, L_M, L_M, L_M, L_M, L_I1, L_IV, L_P, 0,
	L_M, L_M, L_M, L_M, L_I1, L_IV, L_P, 0, L_M, L_M, L_M, L_M, L_I1, L_IV, L_P, 0,
	R8x(0), R8x(0), R8x(0), R8x(0),
	0, 0, L_M, L_M, L_P, L_P, L_P, L_P, L_IV, L_M | L_IV, L_I1, L_M | L_I1, 0, 0, 0, 0,
	R8x(L_I1), R8x(L_I1),
	L_M | L_I1, L_M | L_IV, L_M | L_I1, L_M | L_I1, L_M, L_M, L_M, L_M, R8x(L_M),
	R8x(0), 0, 0, L_IV | L_I2, 0, 0, 0, 0, 0,
	L_IA, L_IA, L_IA, L_IA, 0, 0, 0, 0, L_I1, L_IV, 0, 0, 0, 0, 0, 0,
	R8x(L_I1), R8x(L_IV),
	L_M | L_I1, L_M | L_I1, L_I2, 0, L_M, L_M, L_M | L_I1, L_M | L_IV, L_I2 | L_I1, 0, L_I2, 0, 0, L_I1, 0, 0,
	L_M, L_M, L_M, L_M, L_I1, L_I1, 0, 0, R8x(L_M),
	R8x(L_I1), L_IV, L_IV, L_IV | L_I2, L_I1, 0, 0, 0, 0,
	L_P, 0, L_P, L_P, 0, 0, L_M | L_G3 | L_I1, L_M | L_G3 | L_IV, 0, 0, 0, 0, 0, 0, L_M, L_M,
};
static u8 len2(u8 op)			/* second byte of 0F xx */
{
	if (op >= 0x80 && op < 0x90) return L_IV;
	if (op == 0xa4 || op == 0xac || op == 0xba) return L_M | L_I1;
	if ((op >= 4 && op < 0x0d) || (op >= 0x30 && op < 0x40) || (op >= 0xc8 && op < 0xd0) || op == 0xff || op == 0x0e || op == 0x0f ||
	    (op >= 0xa0 && op < 0xa3) || (op >= 0xa8 && op < 0xab)) return 0;
	return L_M;
}
typedef struct { CPUI386 *cpu; u32 la, have, n; } Lens;
/* make sure byte n-1 of the instruction is in fbuf, taking the next page's first bytes when it is needed */
static void len_need(Lens *l, u32 n)
{
	CPUI386 *cpu = l->cpu;
	l->n = n;
	while (l->have < n && l->have < sizeof cpu->fbuf) {
		u32 la = l->la + l->have;
		cpu->fbuf[l->have++] = lin_rd(cpu, cpu->tlb, la, 1);
	}
}
COLD u32 insn_len(CPUI386 *cpu, u32 la, u32 have)
{
	Lens l = { cpu, la, have, 0 };
	const u8 *b = cpu->fbuf;
	u32 o32 = cpu->dasz, a32 = cpu->dasz, i = 0, f;
	for (;;) {
		len_need(&l, i + 1);
		f = len1[b[i]];
		if (!(f & L_P) || i >= 16) break;
		if (b[i] == 0x66) o32 = cpu->dasz ^ 32;
		if (b[i] == 0x67) a32 = cpu->dasz ^ 32;
		i++;
	}
	u8 op = b[i++];
	u32 regs = 0;
	if (f == L_0F) { len_need(&l, i + 1); regs = (u32)b[i] - 0x20 < 7; f = len2(b[i++]); }
	if (f & L_M) {
		len_need(&l, i + 1);
		u32 m = b[i++], mod = m >> 6, rm = m & 7;
		if ((f & L_G3) && ((m >> 3) & 7) > 1) f &= ~(L_I1 | L_IV);
		if (op >= 0xd8 && op < 0xe0 && (cpu->cr0 & 12)) mod = 3;	/* #NM comes before the address bytes */
		if (regs) mod = 3;	/* MOV to and from CRn, DRn, TRn (0F 20-26): always registers, mod is not looked at */
		if (mod != 3) {
			if (a32) {
				if (rm == 4) { len_need(&l, i + 1); rm = b[i++] & 7; }
				i += mod == 1 ? 1 : mod == 2 || rm == 5 ? 4 : 0;
			} else i += mod == 1 ? 1 : mod == 2 || rm == 6 ? 2 : 0;
		}
	}
	if (f & L_I1) i += 1;
	if (f & L_I2) i += 2;
	if (f & L_IV) i += o32 ? 4 : 2;
	if (f & L_IA) i += a32 ? 4 : 2;
	len_need(&l, i);
	return i;
}

/* Prepare to run the instruction at eip: returns its host address, sets pcbase/page/pgsize/lim. Counts the instruction
 * once its first byte has been read (a fault before that does not count). */
#define LIM_OFF 4081		/* an instruction starting below this (15 bytes at most) stays in the page */
NOINL VNB386_HOT const u8 *code_at_full(CPUI386 *cpu, u32 eip)
{
	u32 la = cpu->seg[CS].base + eip, off = la & 4095, span = 4096;
	const u8 *h;
	if (UNLIKELY(PAGE(la) != cpu->cp_la)) {
		Tlb *e = tlb_get(cpu, cpu->tlb, la, 0);
		if (UNLIKELY(TLB_IO(e))) {		/* running from a device or from nowhere: byte by byte */
			cpu->fbuf[0] = lin_rd(cpu, cpu->tlb, la, 1);
			cpu->left--;
			insn_len(cpu, la, 1);
			goto buffer;
		}
		cpu->cp_la = PAGE(la);
		cpu->cp_host = TLB_HOST(e, PAGE(la));
	}
	h = cpu->cp_host + off;
	cpu->left--;
	if (LIKELY(off < LIM_OFF)) cpu->lim = cpu->cp_host + LIM_OFF;
	else {
		const Tlb *e = &cpu->tlb[(la >> 12) & (TLB_N - 1)], *e2 = &cpu->tlb[((la >> 12) + 1) & (TLB_N - 1)];
		if (e->rtag == PN(la) && e2->rtag == PN(la) + 1 && e->add == e2->add) {	/* the next page follows in host memory too */
			cpu->lim = cpu->cp_host + 4096 + LIM_OFF;
			span = 8192;
			goto direct;
		}
		u32 in = 4096 - off;
		memcpy(cpu->fbuf, h, in);
		cpu->lim = NULL;
		if (insn_len(cpu, la, in) > in) goto buffer;
	}
direct:
	cpu->pcbase = h - (uintptr_t)eip;
	{
		u32 lo = 0, hi = span;		/* offsets in the page that a jump may reach without its EIP wrapping */
		if (cpu->eipm == 0xffff) {
			if (eip < off) lo = off - eip;
			if (eip > 0xffff) hi = lo;
			else if (0x10000 - eip < span - off) hi = off + (0x10000 - eip);
		}
		cpu->page = cpu->cp_host + lo;
		cpu->pgsize = hi - lo;
	}
	return h;
buffer:
	cpu->pgsize = 0;
	cpu->lim = NULL;
	cpu->pcbase = cpu->fbuf - (uintptr_t)eip;
	return cpu->fbuf;
}

/* Paging off: linear = physical and RAM is one block, so `page' is the whole stretch of plain RAM around the instruction (0 to
 * 9FFFF, or C0000 to the end), cut for 16-bit code to EIP 0 to FFFF. `lim' stops 15 bytes before
 * the stretch ends, not at EIP FFFF: running straight on never wrapped, and a jump from beyond is judged by its target. */
NOINL const u8 *code_at_flat(CPUI386 *cpu, u32 eip)
{
	u32 la = cpu->seg[CS].base + eip, below = la, above, end = 0xa0000;
	if (la >= 0xa0000) { below = la - 0xc0000; end = cpu->ram_end; }
	if (la - 0xa0000 < 0x20000 || end > cpu->ram_end || end < 4096 || la >= end - 15) return code_at_full(cpu, eip);
	const u8 *h = cpu->mem + la;
	above = end - la;
	if (cpu->eipm == 0xffff) {
		if (eip > 0xffff) return code_at_full(cpu, eip);
		if (eip < below) below = eip;
		if (0x10000 - eip < above) above = 0x10000 - eip;
	}
	cpu->lim = cpu->mem + end - 15;
	cpu->page = h - below;
	cpu->pgsize = below + above;
	cpu->pcbase = h - (uintptr_t)eip;
	cpu->left--;
	return h;
}
/* Paging off. pcbase and lim tell whether the stretch of last time still holds (whatever changes the translation or the size of
 * the code segment clears lim); else the quick case is 16-bit code whose 64 KB all lie in RAM. */
NOINL VNB386_HOT const u8 *code_at_real(CPUI386 *cpu, u32 eip, u32 base)
{
	const u8 *pb = cpu->mem + base, *h = pb + (uintptr_t)eip;
	if (pb == cpu->pcbase) {
		if (UNLIKELY((uintptr_t)h - (uintptr_t)cpu->page >= cpu->pgsize || h >= cpu->lim)) return code_at_flat(cpu, eip);
	} else {
		if (UNLIKELY((base >= cpu->low_max && (base < 0xc0000 || base + 0x10010 >= cpu->ram_end)) || (cpu->eipm >> 16) || (eip >> 16)))
			return code_at_flat(cpu, eip);
		cpu->lim = base < 0xa0000 ? cpu->mem + 0xa0000 - 15 : cpu->ram_lim;
		cpu->pcbase = cpu->page = pb;
		cpu->pgsize = 0x10000;
	}
	cpu->left--;
	return h;
}
/* Paging on: one page, when it is in the TLB, the instruction is not at its end, and EIP does not reach 64K in it (which only
 * matters with 16-bit EIP). A jump below EIP 0 is left to the slow way for 32-bit code too: same result. (Joining pages that
 * follow each other in the host as well was tried: it saves 6 % of the calls in enhanced mode and costs more.) */
NOINL VNB386_HOT const u8 *code_at(CPUI386 *cpu, u32 eip)
{
	u32 base = cpu->seg[CS].base;
	if (!(cpu->cr0 & CR0_PG)) return code_at_real(cpu, eip, base);
	u32 la = base + eip, off = la & 4095, size = 4096;
	const Tlb *e = &cpu->tlb[(la >> 12) & (TLB_N - 1)];
	if (UNLIKELY(e->rtag != PN(la) || off >= LIM_OFF)) return code_at_full(cpu, eip);
	const u8 *h = TLB_HOST(e, la), *host = h - off, *pb = h - (uintptr_t)eip;
	cpu->pcbase = pb;
	cpu->cp_host = host;
	cpu->lim = host + LIM_OFF;
	cpu->cp_la = la - off;
	cpu->left--;
	if (UNLIKELY(eip - off > 0xf000)) {		/* EIP of the page's first byte: negative, or the page reaches 64K */
		if (eip < off) { host = pb; size -= off - eip; }
		else if (cpu->eipm == 0xffff) { cpu->left++; return code_at_full(cpu, eip); }
	}
	cpu->page = host;
	cpu->pgsize = size;
	return h;
}

/* the slice must end now, dropping what is left of it */
#define STOP_SLICE() do { cpu->cyc_end -= cpu->left; cpu->left = 0; } while (0)
#if VNB386_FPU
#include "fpu387.inc"
#endif
#include "loop.inc"

#if VNB386_ASM
/* The two doors of fast.S into C. vnb386_enter is the loop's `enter_eip': called with next_ip set at a jump out of the
 * page, a page end, the end of a slice and after an instruction that changed where code comes from. NULL: the slice
 * is over. */
void vnb386_run(CPUI386 *cpu);
const u8 *vnb386_enter(CPUI386 *cpu)
{
	u32 neip = cpu->next_ip;
	const u8 *pc;
	if (VNB386_TRAP && UNLIKELY(cpu->trap)) single_step(cpu, neip);
	if (cpu->left <= 0) return NULL;
	cpu->asz = cpu->dasz;
	cpu->segD = &cpu->seg[DS];
	cpu->segS = &cpu->seg[SS];
	cpu->rep = 0;
	cpu->ip = neip;
	cpu->pc0 = NULL;
	pc = code_at(cpu, neip);
	if (VNB386_TRAP && UNLIKELY(cpu->fl & F_TF)) { cpu->trap = true; cpu->lim = NULL; }
	cpu->pc0 = pc;
	return pc;
}
#ifdef VNB386_ASM_STATS
u32 vnb386_stats[514];			/* instructions fast.S gave to C, by opcode (256.. = 0F xx); [512] enters */
#endif
const u8 *vnb386_one(CPUI386 *cpu, const u8 *pc)
{
#ifdef VNB386_ASM_STATS
	const u8 *q = pc;
	while (len1[*q] == L_P) q++;
	vnb386_stats[*q == 0x0f ? 256 + q[1] : *q]++;
#endif
	return run(cpu, pc);
}
/* Instructions that fast.S decodes and C carries out. Flags, left and pc0 are in cpu when these are called; they may
 * raise faults. Each does what its handler in loop.inc / ops.inc does. */
void vnb386_h_sreg(CPUI386 *cpu, u32 i, u32 v)
{
	seg_load(cpu, i, v);
	if (i == SS) { ONE_MORE(); cpu->trap = false; }
}
void vnb386_h_popseg(CPUI386 *cpu, u32 i, u32 nb)
{
	u32 sp_ = R32(SP), mask = cpu->spm;
	seg_load(cpu, i, rd16(cpu, &cpu->seg[SS], sp_ & mask));
	if (i == SS) { sp_set(cpu, sp_ + nb, mask); ONE_MORE(); cpu->trap = false; }
	else sp_set(cpu, sp_ + nb, cpu->spm);
}
void vnb386_h_pushf(CPUI386 *cpu, u32 nb)
{
	if ((cpu->fl & F_VM) && IOPL_() < 3) GP0();
	u32 f = get_flags(cpu), s0 = R32(SP), k = cpu->spm, at = (s0 - nb) & k;
	if (nb == 4) wr32(cpu, &cpu->seg[SS], at, f & ~(F_RF | F_VM)); else wr16(cpu, &cpu->seg[SS], at, f);
	R32(SP) = (s0 & ~k) | at;
}
void vnb386_h_popf(CPUI386 *cpu, u32 nb)
{
	popf(cpu, nb);
	IRQ_WINDOW();
	if (VNB386_TRAP && (cpu->fl & F_TF)) cpu->lim = NULL;
}
void vnb386_h_sti(CPUI386 *cpu)
{
	if (IOPL_() < cpu->cpl) GP0();
	cpu->fl |= F_IF;
	if (cpu->intr && cpu->left > 1) { cpu->cyc_end -= cpu->left - 1; cpu->left = 1; }
	ONE_MORE();
}
void vnb386_h_ud(CPUI386 *cpu) { UD(); }
void vnb386_h_cr3(CPUI386 *cpu, u32 v) { cr_write(cpu, 3, v); }
void vnb386_h_ldt(CPUI386 *cpu, Seg *s, u32 a, u32 how)	/* LGDT, LIDT: how = bytes | 8 for LIDT */
{
	if (cpu->cpl) GP0();
	u32 v = rd16(cpu, s, a), b = rd32(cpu, s, a + 2);
	if ((how & 7) == 2) b &= 0xffffff;
	if (how & 8) { cpu->idt_base = b; cpu->idt_limit = v; }
	else { cpu->gdt_base = b; cpu->gdt_limit = v; dc_flush(cpu); }
}
void vnb386_h_pusha(CPUI386 *cpu, u32 nb) { pusha(cpu, nb); }
void vnb386_h_popa(CPUI386 *cpu, u32 nb) { popa(cpu, nb); }
void vnb386_h_enter(CPUI386 *cpu, u32 nb, u32 size, u32 level) { enter(cpu, nb, size, level); }
void vnb386_h_io(CPUI386 *cpu, u32 port, u32 how)	/* how = bytes, + 8 for OUT */
{
	u32 n = how & 7;
	io_check(cpu, port, n);
	if (how & 8) io_out(cpu, port, n == 1 ? R8(AX) : n == 2 ? R16(AX) : R32(AX), n);
	else {
		u32 v = io_in(cpu, port, n);
		if (n == 1) R8(AX) = v; else if (n == 2) R16(AX) = v; else R32(AX) = v;
	}
}
void vnb386_h_muldiv(CPUI386 *cpu, u32 op, u32 v, u32 nb)
{
	if (nb == 1) muldiv8(cpu, op, v); else if (nb == 2) muldiv16(cpu, op, v); else muldiv32(cpu, op, v);
}
u32 vnb386_h_imul(CPUI386 *cpu, u32 a, u32 b, u32 nb) { return nb == 2 ? imul16(cpu, a, b) : imul32(cpu, a, b, NULL); }
void vnb386_h_lseg(CPUI386 *cpu, Seg *s, u32 a, u32 how)	/* LES LDS LSS LFS LGS: how = segment | bytes << 4 | register << 8 */
{
	u32 nb = (how >> 4) & 7, v = nb == 2 ? rd16(cpu, s, a) : rd32(cpu, s, a), sel = rd16(cpu, s, a + nb);
	seg_load(cpu, how & 7, sel);
	if (nb == 2) R16(how >> 8) = v; else R32(how >> 8) = v;
}
/* far transfers: fast.S has put the EIP behind the instruction into next_ip; they leave the target there */
void vnb386_h_far(CPUI386 *cpu, u32 sel, u32 off, u32 how)	/* CALL / JMP ptr16:16/32: how = bytes, + 16 for CALL */
{
	if (!far_to_plain(cpu, sel, off, how & 7, how >> 4)) far_to(cpu, sel, off, how & 7, how >> 4);
}
void vnb386_h_farmem(CPUI386 *cpu, Seg *s, u32 a, u32 how)	/* the same through memory (FF /3, /5) */
{
	u32 nb = how & 7, v = nb == 2 ? rd16(cpu, s, a) : rd32(cpu, s, a), sel = rd16(cpu, s, a + nb);
	if (!far_to_plain(cpu, sel, v, nb, how >> 4)) far_to(cpu, sel, v, nb, how >> 4);
}
void vnb386_h_farret(CPUI386 *cpu, u32 nb, u32 imm) { if (!far_ret_plain(cpu, nb, imm)) far_ret(cpu, nb, imm, 0); }
void vnb386_h_iret(CPUI386 *cpu, u32 nb) { if (nb == 2) iret16(cpu); else iret32(cpu); IRQ_WINDOW(); }
void vnb386_h_int(CPUI386 *cpu, u32 vec) { soft_int(cpu, vec); }
void vnb386_h_string(CPUI386 *cpu, u32 opc, u32 nb)	/* A4-A7, AA-AF; nb = 1, 2, 4 */
{
	static void (*const fn[6][3])(CPUI386 *) = {
		{ movs1, movs2, movs4 }, { cmps1, cmps2, cmps4 }, { 0, 0, 0 },
		{ stos1, stos2, stos4 }, { lods1, lods2, lods4 }, { scas1, scas2, scas4 } };
	fn[(opc - 0xa4) >> 1][nb >> 1](cpu);
}
#define run(cpu) vnb386_run(cpu)
#endif

/* -------------------------------------------------------- public functions */
void cpui386_step(CPUI386 *cpu, int stepcount)
{
	jmp_buf jb;
	cpu->jb = &jb;
	if (cpu->intr && (cpu->fl & F_IF)) {
		cpu->intr = false;
		cpu->halt = false;
		int no = cpu->cb.pic_read_irq(cpu->cb.pic);
		if (!setjmp(jb)) deliver(cpu, no, 0, 0, 0);
		else exception(cpu);
	}
	if (cpu->halt || stepcount <= 0) return;
	cpu->left = stepcount;
	cpu->cyc_end += stepcount;
	cpu->pc0 = NULL;
	if (!setjmp(jb)) run(cpu);
	else {
		if (cpu->pc0) cpu->ip = (u32)(cpu->pc0 - cpu->pcbase);
		cpu->next_ip = cpu->ip;
		exception(cpu);
	}
	cpu->cyc_end -= cpu->left;
	cpu->left = 0;
	cpu->pc0 = NULL;
}
bool cpui386_exec(CPUI386 *cpu, int stepcount)	/* as step, but an exception is only reported */
{
	jmp_buf jb;
	volatile bool ok = true;
	cpu->jb = &jb;
	cpu->left = stepcount;
	cpu->cyc_end += stepcount;
	cpu->pc0 = NULL;
	if (!setjmp(jb)) run(cpu);
	else {
		if (cpu->pc0) cpu->ip = (u32)(cpu->pc0 - cpu->pcbase);
		cpu->next_ip = cpu->ip;
		ok = false;
	}
	cpu->cyc_end -= cpu->left;
	cpu->left = 0;
	cpu->pc0 = NULL;
	return ok;
}
long cpui386_get_cycle(CPUI386 *cpu) { return (long)(cpu->cyc_end - (unsigned long)cpu->left); }
u32 vnb386_current_ip(CPUI386 *cpu, u32 *cs)
{
	if (cs) *cs = cpu->seg[CS].sel;
	return cpu->pc0 ? (u32)(cpu->pc0 - cpu->pcbase) : cpu->next_ip;
}
void cpui386_raise_irq(CPUI386 *cpu) { cpu->intr = true; }
void vnb386_win(CPUI386 *cpu, const memwin_t *w) { cpu->win = w; }
void vnb386_direct(CPUI386 *cpu, u32 pa, u32 len, u8 *host)
{
	cpu->dir_pa = pa;
	cpu->dir_len = len;
	cpu->dir_host = host;
	tlb_flush(cpu);
}
void vnb386_hole(CPUI386 *cpu, u32 pa, u32 len)
{
	cpu->hole_pa = pa;
	cpu->hole_len = len;
	if (len) memset(cpu->mem + pa, 0xff, len);	/* code runs from here directly when paging is off */
	tlb_flush(cpu);
}
void cpui386_set_gpr(CPUI386 *cpu, int i, u32 val) { cpu->r[i].d = val; }
#if VNB386_FPU
void cpui386_enable_fpu(CPUI386 *cpu) { cpu->fpu.on = 1; cpu->cr0 |= CR0_ET; fpu_init(&cpu->fpu); }
#else
void cpui386_enable_fpu(CPUI386 *cpu) { (void)cpu; }		/* there is none */
#endif
int cpui386_get_excno(CPUI386 *cpu) { return cpu->excno; }
u32 cpui386_get_excerr(CPUI386 *cpu) { return cpu->excerr; }

void cpui386_reset(CPUI386 *cpu)
{
	for (int i = 0; i < 8; i++) {
		cpu->r[i].d = 0;
		cpu->dr[i] = 0;
		memset(&cpu->seg[i], 0, sizeof(Seg));
		if (STRICT) cpu->seg[i].limit = 0xffff;
	}
	cpu->cr0 = cpu->cr2 = cpu->cr3 = 0;
	cpu->gdt_base = cpu->gdt_limit = cpu->idt_base = 0;
	cpu->idt_limit = 0x3ff;
	cpu->halt = cpu->trap = false;
	set_flags(cpu, 2);
	set_cpl(cpu, 0);
	cpu->seg[CS].sel = 0xf000;
	cpu->seg[CS].base = 0xf0000;
	for (int i = 0; i < 8; i++) seg_loaded(cpu, i);
	cpu->ip = cpu->next_ip = 0xfff0;
	cpu->pc0 = NULL;
	cpu->excno = 0;
	cpu->excerr = 0;
	tlb_flush(cpu);
#if VNB386_FPU
	if (cpu->fpu.on) { cpu->cr0 = CR0_ET; fpu_init(&cpu->fpu); }
#endif
}
static void seg_flat(CPUI386 *cpu, int i, u32 sel, u32 attr)
{
	Seg *s = &cpu->seg[i];
	s->sel = sel;
	s->base = 0;
	s->limit = 0xffffffffu;
	s->attr = attr;
	seg_loaded(cpu, i);
}
void cpui386_reset_pm(CPUI386 *cpu, uint32_t start_addr)
{
	cpui386_reset(cpu);
	cpu->cr0 = CR0_PE;
	seg_flat(cpu, CS, 0x08, A_BIG | A_G | 0x9b);
	seg_flat(cpu, SS, 0x10, A_BIG | A_G | 0x93);
	seg_flat(cpu, DS, 0x10, A_BIG | A_G | 0x93);
	seg_flat(cpu, ES, 0x10, A_BIG | A_G | 0x93);
	mode_changed(cpu);
	cpu->next_ip = start_addr;
}
CPUI386 *cpui386_new(int gen, char *phys_mem, int64_t phys_mem_size, CPU_CB **cb)
{
	CPUI386 *cpu = calloc(1, sizeof *cpu);
	if (!cpu) return NULL;
	cpu->gen = gen;
	cpu->flmask = gen == 3 ? 0x37fd7 : gen == 4 ? 0x77fd7 : 0x277fd7;
	cpu->mem = (u8 *)phys_mem;
	cpu->mem_last = (u32)(phys_mem_size - 1);
	cpu->ram_end = phys_mem_size > 0xe0000000ll ? 0xe0000000u : PAGE((u32)phys_mem_size);
	cpu->low_max = cpu->ram_end >= 0xa0000 ? 0x8fff0 : 0;
	cpu->ram_lim = cpu->mem + cpu->ram_end - 15;
	memset(cpu->tlbmap, 0xff, sizeof cpu->tlbmap);	/* the first flush empties everything */
	cpu->dcmap = DC_N < 32 ? (1u << (DC_N & 31)) - 1 : 0xffffffffu;
	cpui386_reset(cpu);
	if (cb) *cb = &cpu->cb;
	return cpu;
}
void cpui386_delete(CPUI386 *cpu) { free(cpu); }

void cpui386_get_state(CPUI386 *cpu, CPUI386_State *s)
{
	memset(s, 0, sizeof *s);
	for (int i = 0; i < 8; i++) { s->gpr[i] = cpu->r[i].d; s->seg[i] = cpu->seg[i].sel; }
	s->ip = cpu->next_ip;
	s->flags = get_flags(cpu);
	s->gdt_base = cpu->gdt_base; s->gdt_limit = cpu->gdt_limit;
	s->idt_base = cpu->idt_base; s->idt_limit = cpu->idt_limit;
	s->cr0 = cpu->cr0; s->cr2 = cpu->cr2; s->cr3 = cpu->cr3;
}
void cpui386_set_state(CPUI386 *cpu, CPUI386_State *s)	/* segments become flat 32-bit, as in the reference */
{
	cpu->cr0 = s->cr0; cpu->cr2 = s->cr2; cpu->cr3 = s->cr3;
	set_flags(cpu, s->flags);
	for (int i = 0; i < 8; i++) {
		cpu->r[i].d = s->gpr[i];
		seg_flat(cpu, i, s->seg[i], A_BIG | A_G | (i == CS ? 0x9b : 0x93));
	}
	set_cpl(cpu, s->seg[CS] & 3);
	if (!PM_()) cpu->codek = cpu->segok = 0;
	cpu->ip = cpu->next_ip = s->ip;
	cpu->pc0 = NULL;
	cpu->gdt_base = s->gdt_base; cpu->gdt_limit = s->gdt_limit;
	cpu->idt_base = s->idt_base; cpu->idt_limit = s->idt_limit;
	tlb_flush(cpu);
}

/* The helpers may be called from a device callback in the middle of an instruction, so they set up a jump buffer of
 * their own and give the old one back. */
#define GUARDED(stmt) GUARDED2(stmt, (void)0)
#define GUARDED2(stmt, after)				\
	jmp_buf jb, *up = cpu->jb;			\
	volatile bool ok = false;			\
	cpu->jb = &jb;					\
	if (!setjmp(jb)) { stmt; ok = true; }		\
	cpu->jb = up;					\
	after;						\
	return ok
bool cpui386_load_seg(CPUI386 *cpu, int seg, int sel) { cpu->by_host = true; GUARDED2(seg_load(cpu, seg, sel), cpu->by_host = false); }
bool cpu_load8(CPUI386 *cpu, int seg, uword addr, u8 *res) { GUARDED(*res = rd_slow(cpu, &cpu->seg[seg], addr, 1)); }
bool cpu_load16(CPUI386 *cpu, int seg, uword addr, u16 *res) { GUARDED(*res = rd_slow(cpu, &cpu->seg[seg], addr, 2)); }
bool cpu_load32(CPUI386 *cpu, int seg, uword addr, u32 *res) { GUARDED(*res = rd_slow(cpu, &cpu->seg[seg], addr, 4)); }
bool cpu_store8(CPUI386 *cpu, int seg, uword addr, u8 val) { GUARDED(wr_slow(cpu, &cpu->seg[seg], addr, val, 1)); }
bool cpu_store16(CPUI386 *cpu, int seg, uword addr, u16 val) { GUARDED(wr_slow(cpu, &cpu->seg[seg], addr, val, 2)); }
bool cpu_store32(CPUI386 *cpu, int seg, uword addr, u32 val) { GUARDED(wr_slow(cpu, &cpu->seg[seg], addr, val, 4)); }
void cpu_setax(CPUI386 *cpu, u16 ax) { R16(AX) = ax; }
u16 cpu_getax(CPUI386 *cpu) { return R16(AX); }
void cpu_setexc(CPUI386 *cpu, int excno, uword excerr) { cpu->excno = excno; cpu->excerr = excerr; }
void cpu_setflags(CPUI386 *cpu, uword set_mask, uword clear_mask) { set_flags(cpu, (get_flags(cpu) | set_mask) & ~clear_mask); }
uword cpu_getflags(CPUI386 *cpu) { return get_flags(cpu); }
void cpu_abort(CPUI386 *cpu, int code)
{
	fprintf(stderr, "vnb386: abort %d at %04x:%08x\n", code, (unsigned)cpu->seg[CS].sel, (unsigned)cpu->next_ip);
	abort();
}
