/* loop.inc: the interpreter loop. One function; every opcode is a label. There is a jump table for each operand size,
 * so the size never has to be tested: the prefix 66 just jumps through the other table. The other prefixes change the
 * state in cpu (segD/segS, asz, rep) and set lim = NULL, which sends the end of this instruction through `boundary',
 * where the defaults come back. An instruction without prefixes pays nothing for any of this. */
static u32 moffs(CPUI386 *cpu, const u8 *pc)
{
	if (cpu->asz) { cpu->pcx = pc + 4; return LD32(pc); }
	cpu->pcx = pc + 2;
	return LD16(pc);
}

#define EIP()	  ((u32)(pc - cpu->pcbase))
#define SPSET(v)  sp_set(cpu, v, cpu->spm)
#define NEXT_	  do {								\
		if (UNLIKELY(pc >= lim)) goto boundary;				\
		int n_ = cpu->left - 1;						\
		if (UNLIKELY(n_ < 0)) goto boundary;				\
		cpu->left = n_;							\
		cpu->pc0 = pc;							\
		goto *tab[*pc++];						\
	} while (0)
#if VNB386_ASM
#define NEXT	  goto boundary		/* one instruction for fast.S, then back */
#elif VNB386_THREADED
#define NEXT	  NEXT_
#else
#define NEXT	  goto next
#endif
/* jump to EIP e: inside the current page it is only a new pointer */
#define JMPTO(e)  do {								\
		u32 e_ = (e);							\
		const u8 *np_ = cpu->pcbase + (uintptr_t)e_;			\
		if (LIKELY((uintptr_t)np_ - (uintptr_t)cpu->page < cpu->pgsize)) { pc = np_; NEXT; }	\
		neip = e_;							\
		goto enter_eip;							\
	} while (0)
/* relative jump: the bounds of `page' already exclude targets whose 16-bit EIP would wrap */
#define JREL(d)   do {								\
		u32 d_ = (d);							\
		const u8 *np_ = pc + (s32)d_;					\
		if (LIKELY((uintptr_t)np_ - (uintptr_t)cpu->page < cpu->pgsize)) { pc = np_; NEXT; }	\
		neip = (EIP() + d_) & cpu->eipm;				\
		goto enter_eip;							\
	} while (0)
#define FARTO(s, o, call) do { cpu->next_ip = EIP(); if (!far_to_plain(cpu, s, o, NB, call)) far_to(cpu, s, o, NB, call); neip = cpu->next_ip; goto enter_eip; } while (0)
/* the slice must not end before the next instruction has run (STI, MOV SS, POP SS) */
#define ONE_MORE() do { if (cpu->left < 1) { cpu->cyc_end += 1 - cpu->left; cpu->left = 1; } } while (0)
#define IRQ_WINDOW() do { if (cpu->intr && (cpu->fl & F_IF)) STOP_SLICE(); } while (0)

COLD NORET void single_step(CPUI386 *cpu, u32 ip)
{
	cpu->trap = false;
	cpu->halt = false;
	cpu->ip = ip;
	cpu->pc0 = NULL;
	cpu->dr[6] |= 0x4000;
	raise_(cpu, X_DB, 0);
}
#define RESET_PREFIXES() do {							\
		cpu->asz = cpu->dasz;						\
		cpu->segD = &cpu->seg[DS];					\
		cpu->segS = &cpu->seg[SS];					\
		cpu->rep = 0;							\
		tab = cpu->dasz ? tab32 : tab16;				\
	} while (0)

#if VNB386_ASM
/* With fast.S the C loop is its helper: it runs the one instruction at pc (prefixes included; fast.S has counted it)
 * and returns where the next one is, if that can run straight on; else NULL with next_ip set, and fast.S calls
 * vnb386_enter. fast.S passes every instruction it has no handler for, and every one whose fast path did not apply
 * (TLB miss, device memory, a fault to raise): so only this code raises faults and calls devices. */
static VNB386_HOT const u8 *run(CPUI386 *cpu, const u8 *pc)
{
#include "optab.inc"
	const void *const *tab;
	const u8 *lim = NULL;
	u32 neip;
	RESET_PREFIXES();
	cpu->pc0 = pc;
	goto *tab[*pc++];
boundary:
	cpu->asz = cpu->dasz;
	cpu->segD = &cpu->seg[DS];
	cpu->segS = &cpu->seg[SS];
	cpu->rep = 0;
	if (LIKELY(pc < cpu->lim && cpu->left)) return pc;
	neip = EIP();
enter_eip:
	(void)lim;
	cpu->next_ip = neip;
	return NULL;
#else
static VNB386_HOT void run(CPUI386 *cpu)
{
#include "optab.inc"
	const void *const *tab;
	const u8 *pc, *lim;
	u32 neip = cpu->next_ip;
	goto enter_eip;

boundary:			/* the end of a prefixed instruction, of the slice, or of the safe part of the page */
	if (LIKELY(pc < cpu->lim && cpu->left)) {
		lim = cpu->lim;
		RESET_PREFIXES();
		cpu->left--;
		cpu->pc0 = pc;
		goto *tab[*pc++];
	}
	neip = EIP();
enter_eip:			/* a jump out of the page, a far transfer, the start of a slice */
	if (VNB386_TRAP && UNLIKELY(cpu->trap)) single_step(cpu, neip);
	if (cpu->left <= 0) { cpu->next_ip = neip; return; }
	RESET_PREFIXES();
	cpu->ip = neip;
	cpu->pc0 = NULL;
	pc = code_at(cpu, neip);
	/* single step: come back to enter_eip after every instruction */
	if (VNB386_TRAP && UNLIKELY(cpu->fl & F_TF)) { cpu->trap = true; cpu->lim = NULL; }
	lim = cpu->lim;
	cpu->pc0 = pc;
	goto *tab[*pc++];
#if !VNB386_THREADED
next:	NEXT_;
#endif
#endif	/* VNB386_ASM */

	/* prefixes */
#define SEGPFX(n, i) B_##n: cpu->segD = cpu->segS = &cpu->seg[i]; lim = NULL; goto *tab[*pc++];
	SEGPFX(26, ES) SEGPFX(2e, CS) SEGPFX(36, SS) SEGPFX(3e, DS) SEGPFX(64, FS) SEGPFX(65, GS)
B_66:	tab = cpu->dasz ? tab16 : tab32; lim = NULL; goto *tab[*pc++];
B_67:	cpu->asz = cpu->dasz ^ 32; lim = NULL; goto *tab[*pc++];
B_f2:	cpu->rep = 2; lim = NULL; goto *tab[*pc++];
B_f3:	cpu->rep = 1; lim = NULL; goto *tab[*pc++];
B_f0:	goto *tab[*pc++];
L16_0f:	goto *tab0f16[*pc++];
L32_0f:	goto *tab0f32[*pc++];

	/* 8-bit operations: shared by both tables */
#define GETE(v)	do { if (m >= 0xc0) v = R8(m & 7); else { RetV r_ = e_rd8(cpu, pc, m); v = VAL_(r_); pc = PC_(r_); } } while (0)
#define ALU_EG(n, op) B_##n: {							\
		u32 m = *pc++, b = R8(m >> 3 & 7);				\
		if (m >= 0xc0) R8(m & 7) = alu(cpu, op, 8, R8(m & 7), b);	\
		else { RetP r_ = e_rw8(cpu, pc, m); u8 *h = PTR_(r_); pc = PC_(r_); *h = alu(cpu, op, 8, *h, b); COMMIT(h, 1); }	\
	} NEXT;
#define ALU_GE(n, op) B_##n: { u32 m = *pc++, b; GETE(b); R8(m >> 3 & 7) = alu(cpu, op, 8, R8(m >> 3 & 7), b); } NEXT;
#define ALU_AI(n, op) B_##n: { u32 b = *pc++; R8(AX) = alu(cpu, op, 8, R8(AX), b); } NEXT;
	ALU_EG(00, ADD) ALU_GE(02, ADD) ALU_AI(04, ADD)
	ALU_EG(08, OR)  ALU_GE(0a, OR)  ALU_AI(0c, OR)
	ALU_EG(10, ADC) ALU_GE(12, ADC) ALU_AI(14, ADC)
	ALU_EG(18, SBB) ALU_GE(1a, SBB) ALU_AI(1c, SBB)
	ALU_EG(20, AND) ALU_GE(22, AND) ALU_AI(24, AND)
	ALU_EG(28, SUB) ALU_GE(2a, SUB) ALU_AI(2c, SUB)
	ALU_EG(30, XOR) ALU_GE(32, XOR) ALU_AI(34, XOR)
B_38:	{ u32 m = *pc++, a; GETE(a); alu(cpu, CMP, 8, a, R8(m >> 3 & 7)); } NEXT;
B_3a:	{ u32 m = *pc++, b; GETE(b); alu(cpu, CMP, 8, R8(m >> 3 & 7), b); } NEXT;
B_3c:	{ u32 b = *pc++; alu(cpu, CMP, 8, R8(AX), b); } NEXT;
B_84:	{ u32 m = *pc++, a; GETE(a); alu(cpu, AND, 8, a, R8(m >> 3 & 7)); } NEXT;
B_a8:	{ u32 b = *pc++; alu(cpu, AND, 8, R8(AX), b); } NEXT;
B_27: B_2f: B_37: B_3f: bcd(cpu, pc[-1]); NEXT;

B_80:	{
		u32 m = *pc++, op = m >> 3 & 7;
		if (m >= 0xc0) {
			u32 b = *pc++, r = alu_sel(cpu, op, 8, R8(m & 7), b);
			if (op != CMP) R8(m & 7) = r;
		} else if (op == CMP) {
			u32 a; RetV r_ = e_rd8(cpu, pc, m); a = VAL_(r_); pc = PC_(r_);
			u32 b = *pc++;
			alu(cpu, CMP, 8, a, b);
		} else {
			RetP r_ = e_rw8(cpu, pc, m); u8 *h = PTR_(r_);
			pc = PC_(r_);
			u32 b = *pc++;
			*h = alu_sel(cpu, op, 8, *h, b);
			COMMIT(h, 1);
		}
	} NEXT;

B_63:	{	/* ARPL */
		u32 m = *pc++, r, d;
		if (!PM_()) UD();
		r = R16(m >> 3 & 7) & 3;
		if (m >= 0xc0) {
			d = R16(m & 7);
			if ((d & 3) < r) { R16(m & 7) = (d & ~3u) | r; set_zf(cpu, 1); } else set_zf(cpu, 0);
		} else {
			RetP r_ = e_rw16(cpu, pc, m); P16 *h = PTR_(r_);
			pc = PC_(r_);
			d = h->v;
			if ((d & 3) < r) { h->v = (d & ~3u) | r; COMMIT(h, 2); set_zf(cpu, 1); } else set_zf(cpu, 0);
		}
	} NEXT;
B_6c:	ins(cpu, 1); NEXT;
B_6e:	outs(cpu, 1); NEXT;

#define JCC(n, c) B_##n: { u32 d = (s8)*pc++; if (c) JREL(d); } NEXT;
	JCC(70, OF_()) JCC(71, !OF_()) JCC(72, CF_()) JCC(73, !CF_())
	JCC(74, ZF_()) JCC(75, !ZF_()) JCC(76, CF_() || ZF_()) JCC(77, !(CF_() || ZF_()))
	JCC(78, SF_()) JCC(79, !SF_()) JCC(7a, PF_(cpu)) JCC(7b, !PF_(cpu))
	JCC(7c, LT_()) JCC(7d, !LT_()) JCC(7e, ZF_() || LT_()) JCC(7f, !(ZF_() || LT_()))
	JCC(eb, 1)
#define CXD()	(cpu->asz ? --R32(CX) : --R16(CX))
#define CXV()	(cpu->asz ? R32(CX) : R16(CX))
	JCC(e0, CXD() && !ZF_()) JCC(e1, CXD() && ZF_()) JCC(e2, CXD()) JCC(e3, !CXV())

B_86:	{
		u32 m = *pc++, g = m >> 3 & 7, t;
		if (m >= 0xc0) { t = R8(m & 7); R8(m & 7) = R8(g); R8(g) = t; }
		else { RetP r_ = e_rw8(cpu, pc, m); u8 *h = PTR_(r_); pc = PC_(r_); t = *h; *h = R8(g); R8(g) = t; COMMIT(h, 1); }
	} NEXT;
B_88:	{
		u32 m = *pc++, v = R8(m >> 3 & 7);
		if (m >= 0xc0) R8(m & 7) = v;
		else { RetP r_ = e_wr8(cpu, pc, m); u8 *h = PTR_(r_); pc = PC_(r_); *h = v; COMMIT(h, 1); }
	} NEXT;
B_8a:	{ u32 m = *pc++, v; GETE(v); R8(m >> 3 & 7) = v; } NEXT;
B_8e:	{
		u32 m = *pc++, i = m >> 3 & 7, v;
		if (i == CS || i > GS) UD();
		if (m >= 0xc0) v = R16(m & 7); else { RetV r_ = e_rd16(cpu, pc, m); v = VAL_(r_); pc = PC_(r_); }
		seg_load(cpu, i, v);
		if (i == SS) { ONE_MORE(); cpu->trap = false; }
	} NEXT;
B_90:	NEXT;
B_9b:	if ((cpu->cr0 & 10) == 10) raise_(cpu, X_NM, 0);
#if VNB386_FPU
	if (cpu->fpu.on) pc = fpu_wait(cpu, pc);
#endif
	NEXT;
B_9e:	set_arith(cpu, (get_arith(cpu) & F_OF) | (R8(4) & ~F_OF)); NEXT;
B_9f:	R8(4) = get_arith(cpu) | 2; NEXT;
B_a0:	{ u32 a = moffs(cpu, pc); pc = cpu->pcx; u32 v = rd8(cpu, cpu->segD, a); R8(AX) = v; } NEXT;
B_a2:	{ u32 a = moffs(cpu, pc); pc = cpu->pcx; u8 *h = rw_ptr(cpu, cpu->segD, a, 1, 0); *h = R8(AX); COMMIT(h, 1); } NEXT;
B_a4:	movs1(cpu); NEXT;
B_a6:	cmps1(cpu); NEXT;
B_aa:	stos1(cpu); NEXT;
B_ac:	lods1(cpu); NEXT;
B_ae:	scas1(cpu); NEXT;
#define MOVI8(n, i) B_##n: R8(i) = *pc++; NEXT;
	MOVI8(b0, 0) MOVI8(b1, 1) MOVI8(b2, 2) MOVI8(b3, 3) MOVI8(b4, 4) MOVI8(b5, 5) MOVI8(b6, 6) MOVI8(b7, 7)
B_c6:	{
		u32 m = *pc++;
		if (m >= 0xc0) { u32 v = *pc++; R8(m & 7) = v; }
		else { RetP r_ = e_wr8(cpu, pc, m); u8 *h = PTR_(r_); pc = PC_(r_); *h = *pc++; COMMIT(h, 1); }
	} NEXT;
#define SHGRP(n, cnt_expr) B_##n: {						\
		u32 m = *pc++, c;						\
		if (m >= 0xc0) { c = (cnt_expr) & 31; if (c) R8(m & 7) = shift8(cpu, m >> 3 & 7, R8(m & 7), c); }	\
		else {								\
			RetP r_ = e_rw8(cpu, pc, m); u8 *h = PTR_(r_); pc = PC_(r_);		\
			c = (cnt_expr) & 31;					\
			if (c) { *h = shift8(cpu, m >> 3 & 7, *h, c); COMMIT(h, 1); }	\
		}								\
	} NEXT;
	SHGRP(c0, *pc++) SHGRP(d0, 1) SHGRP(d2, R8(CX))
#undef SHGRP
	/* INT3 and INTO arrive as exceptions (no DPL check, end of the slice), with EIP after them */
B_cc:	cpu->ip = EIP(); cpu->pc0 = NULL; raise_(cpu, X_BP, 0);
B_ce:	if (!OF_()) NEXT;
	cpu->ip = EIP(); cpu->pc0 = NULL; raise_(cpu, X_OF, 0);
B_cd:	{ u32 v = *pc++; cpu->next_ip = EIP(); soft_int(cpu, v); neip = cpu->next_ip; goto enter_eip; }
B_d4:	{
		u32 n = *pc++, al = R8(AX);
		if (!n) raise_(cpu, X_DE, 0);
		R8(4) = al / n;
		R8(AX) = al % n;
		set_szp(cpu, 8, al % n, 0, 0);
	} NEXT;
B_d5:	{ u32 n = *pc++, v = (R8(AX) + R8(4) * n) & 0xff; R16(AX) = v; set_szp(cpu, 8, v, 0, 0); } NEXT;
B_d6:	R8(AX) = CF_() ? 0xff : 0; NEXT;
B_d7:	{
		u32 a = R32(BX) + R8(AX);
		if (!cpu->asz) a &= 0xffff;
		R8(AX) = rd8(cpu, cpu->segD, a);
	} NEXT;
B_d8:	{	/* no FPU: with EM and TS clear the instruction does nothing */
		if (cpu->cr0 & 12) raise_(cpu, X_NM, 0);
#if VNB386_FPU
		if (cpu->fpu.on) { pc = fpu_esc(cpu, pc, tab == tab32); NEXT; }
#endif
		u32 m = *pc++;
		Seg *s;
		if (m < 0xc0) { pc = PC_(e_ea(cpu, pc, m, &s)); }
	} NEXT;
B_e4:	{ u32 p = *pc++; io_check(cpu, p, 1); R8(AX) = io_in(cpu, p, 1); } NEXT;
B_e6:	{ u32 p = *pc++; io_check(cpu, p, 1); io_out(cpu, p, R8(AX), 1); } NEXT;
B_ec:	{ u32 p = R16(DX); io_check(cpu, p, 1); R8(AX) = io_in(cpu, p, 1); } NEXT;
B_ee:	{ u32 p = R16(DX); io_check(cpu, p, 1); io_out(cpu, p, R8(AX), 1); } NEXT;
B_f4:	if (cpu->cpl) GP0();
	cpu->halt = true;
	STOP_SLICE();
	NEXT;
B_f5:	set_cf(cpu, !CF_()); NEXT;
B_f8:	set_cf(cpu, 0); NEXT;
B_f9:	set_cf(cpu, 1); NEXT;
B_fa:	if (IOPL_() < cpu->cpl) GP0();
	cpu->fl &= ~F_IF; NEXT;
B_fb:	if (IOPL_() < cpu->cpl) GP0();
	cpu->fl |= F_IF;
	if (cpu->intr && cpu->left > 1) { cpu->cyc_end -= cpu->left - 1; cpu->left = 1; }
	ONE_MORE();
	NEXT;
B_fc:	cpu->fl &= ~F_DF; NEXT;
B_fd:	cpu->fl |= F_DF; NEXT;
B_f6:	{
		u32 m = *pc++, op = m >> 3 & 7, v;
		if (op == 2 || op == 3) {
			if (m >= 0xc0) R8(m & 7) = op == 2 ? ~(u32)R8(m & 7) : alu(cpu, SUB, 8, 0, R8(m & 7));
			else {
				RetP r_ = e_rw8(cpu, pc, m); u8 *h = PTR_(r_);
				pc = PC_(r_);
				*h = op == 2 ? ~(u32)*h : alu(cpu, SUB, 8, 0, *h);
				COMMIT(h, 1);
			}
			NEXT;
		}
		GETE(v);
		if (op < 2) { u32 b = *pc++; alu(cpu, AND, 8, v, b); }
		else muldiv8(cpu, op, v);
	} NEXT;
B_fe:	{
		u32 m = *pc++, op = m >> 3 & 7;
		if (op > 1) UD();
		if (m >= 0xc0) R8(m & 7) = incdec(cpu, 8, R8(m & 7), op ? -1 : 1);
		else { RetP r_ = e_rw8(cpu, pc, m); u8 *h = PTR_(r_); pc = PC_(r_); *h = incdec(cpu, 8, *h, op ? -1 : 1); COMMIT(h, 1); }
	} NEXT;
B_ud:	UD();

	/* 0F xx that do not depend on the operand size */
B_f06:	if (STRICT && cpu->cpl) GP0();
	cpu->cr0 &= ~CR0_TS; NEXT;
B_f09:	NEXT;
B_f0d:	{ u32 m = *pc++; Seg *s; if (m < 0xc0) { pc = PC_(e_ea(cpu, pc, m, &s)); } } NEXT;
B_f20:	{
		if (cpu->cpl) GP0();
		u32 m = *pc++, i = m >> 3 & 7;
		if (i != 0 && i != 2 && i != 3 && i != 4) UD();
		R32(m & 7) = i == 0 ? cpu->cr0 : i == 2 ? cpu->cr2 : i == 3 ? cpu->cr3 : 0;
	} NEXT;
B_f22:	{
		if (cpu->cpl) GP0();
		u32 m = *pc++;
		cr_write(cpu, m >> 3 & 7, R32(m & 7));
		goto boundary;		/* the code page may be another one now */
	}
B_f21:	{ if (STRICT && cpu->cpl) GP0(); u32 m = *pc++; R32(m & 7) = cpu->dr[m >> 3 & 7]; } NEXT;
B_f23:	{ if (STRICT && cpu->cpl) GP0(); u32 m = *pc++; cpu->dr[m >> 3 & 7] = R32(m & 7); } NEXT;
B_f24:	pc++; NEXT;
#define SETCC(n, c) B_##n: {							\
		u32 m = *pc++, v = (c) ? 1 : 0;					\
		if (m >= 0xc0) R8(m & 7) = v;					\
		else { RetP r_ = e_wr8(cpu, pc, m); u8 *h = PTR_(r_); pc = PC_(r_); *h = v; COMMIT(h, 1); }	\
	} NEXT;
	SETCC(f90, OF_()) SETCC(f91, !OF_()) SETCC(f92, CF_()) SETCC(f93, !CF_())
	SETCC(f94, ZF_()) SETCC(f95, !ZF_()) SETCC(f96, CF_() || ZF_()) SETCC(f97, !(CF_() || ZF_()))
	SETCC(f98, SF_()) SETCC(f99, !SF_()) SETCC(f9a, PF_(cpu)) SETCC(f9b, !PF_(cpu))
	SETCC(f9c, LT_()) SETCC(f9d, !LT_()) SETCC(f9e, ZF_() || LT_()) SETCC(f9f, !(ZF_() || LT_()))
B_fa2:	cpuid(cpu); NEXT;
B_fb0:	{	/* CMPXCHG r/m8 */
		u32 m = *pc++, g = m >> 3 & 7, v;
		if (m >= 0xc0) {
			v = R8(m & 7);
			alu(cpu, CMP, 8, R8(AX), v);
			if (ZF_()) R8(m & 7) = R8(g); else R8(AX) = v;
		} else {
			RetP r_ = e_rw8(cpu, pc, m); u8 *h = PTR_(r_);
			pc = PC_(r_);
			v = *h;
			alu(cpu, CMP, 8, R8(AX), v);
			if (ZF_()) { *h = R8(g); COMMIT(h, 1); } else R8(AX) = v;
		}
	} NEXT;
B_fc0:	{	/* XADD r/m8 */
		u32 m = *pc++, g = m >> 3 & 7, v, r;
		if (m >= 0xc0) { v = R8(m & 7); r = alu(cpu, ADD, 8, v, R8(g)); R8(g) = v; R8(m & 7) = r; }
		else {
			RetP r_ = e_rw8(cpu, pc, m); u8 *h = PTR_(r_);
			pc = PC_(r_);
			v = *h;
			*h = alu(cpu, ADD, 8, v, R8(g));
			R8(g) = v;
			COMMIT(h, 1);
		}
	} NEXT;
#undef GETE
#undef ALU_EG
#undef ALU_GE
#undef ALU_AI

#define SZ 16
#include "ops.inc"
#define SZ 32
#include "ops.inc"
}
