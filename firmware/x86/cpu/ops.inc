/* ops.inc: the handlers whose work depends on the operand size. Included twice by loop.inc, with SZ = 16 and 32.
 * Label names: L16_89, L32_89; second page of the opcode map L16_f89 and so on. */
#define P_(a, b, c) a##b##c
#define P2_(a, b, c) P_(a, b, c)
#define L(n)	P2_(L, SZ, _##n)
#if SZ == 16
#define NB	2
#define RV(i)	R16(i)
#define E_RD	e_rd16
#define E_RW	e_rw16
#define E_WR	e_wr16
#define RDV	rd16
#define WRV	wr16
#define LDV	LD16
#define STV	ST16
#define PV	P16
#define SHV	shift16
#define MULDIV	muldiv16
#define STR(x)	x##2
#else
#define NB	4
#define RV(i)	R32(i)
#define E_RD	e_rd32
#define E_RW	e_rw32
#define E_WR	e_wr32
#define RDV	rd32
#define WRV	wr32
#define LDV	LD32
#define STV	ST32
#define PV	P32
#define SHV	shift32
#define MULDIV	muldiv32
#define STR(x)	x##4
#endif
#define IMMV()	(pc += NB, LDV(pc - NB))
#define PUSHV(v) do {								\
		u32 v_ = (v), s0_ = R32(SP), k_ = cpu->spm, at_ = (s0_ - NB) & k_;	\
		u32 ns_ = (s0_ & ~k_) | at_;					\
		WRV(cpu, &cpu->seg[SS], at_, v_);				\
		R32(SP) = ns_;							\
	} while (0)
#define POPV(var) do {								\
		u32 s0_ = R32(SP), k_ = cpu->spm, ns_ = (s0_ & ~k_) | ((s0_ + NB) & k_);	\
		var = RDV(cpu, &cpu->seg[SS], s0_ & k_);			\
		R32(SP) = ns_;							\
	} while (0)
/* v = the r/m operand */
#define GETE(v)	do { if (m >= 0xc0) v = RV(m & 7); else { RetV r_ = E_RD(cpu, pc, m); v = VAL_(r_); pc = PC_(r_); } } while (0)

#define ALU_EG(n, op) L(n): {							\
		u32 m = *pc++, b = RV(m >> 3 & 7);				\
		if (m >= 0xc0) RV(m & 7) = alu(cpu, op, SZ, RV(m & 7), b);	\
		else { RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_); pc = PC_(r_);			\
			h->v = alu(cpu, op, SZ, h->v, b); COMMIT(h, NB); }	\
	} NEXT;
#define ALU_GE(n, op) L(n): {							\
		u32 m = *pc++, b; GETE(b);					\
		RV(m >> 3 & 7) = alu(cpu, op, SZ, RV(m >> 3 & 7), b);		\
	} NEXT;
#define ALU_AI(n, op) L(n): { u32 b = IMMV(); RV(AX) = alu(cpu, op, SZ, RV(AX), b); } NEXT;
	ALU_EG(01, ADD) ALU_GE(03, ADD) ALU_AI(05, ADD)
	ALU_EG(09, OR)  ALU_GE(0b, OR)  ALU_AI(0d, OR)
	ALU_EG(11, ADC) ALU_GE(13, ADC) ALU_AI(15, ADC)
	ALU_EG(19, SBB) ALU_GE(1b, SBB) ALU_AI(1d, SBB)
	ALU_EG(21, AND) ALU_GE(23, AND) ALU_AI(25, AND)
	ALU_EG(29, SUB) ALU_GE(2b, SUB) ALU_AI(2d, SUB)
	ALU_EG(31, XOR) ALU_GE(33, XOR) ALU_AI(35, XOR)
L(39): { u32 m = *pc++, a; GETE(a); alu(cpu, CMP, SZ, a, RV(m >> 3 & 7)); } NEXT;
L(3b): { u32 m = *pc++, b; GETE(b); alu(cpu, CMP, SZ, RV(m >> 3 & 7), b); } NEXT;
L(3d): { u32 b = IMMV(); alu(cpu, CMP, SZ, RV(AX), b); } NEXT;
L(85): { u32 m = *pc++, a; GETE(a); alu(cpu, AND, SZ, a, RV(m >> 3 & 7)); } NEXT;
L(a9): { u32 b = IMMV(); alu(cpu, AND, SZ, RV(AX), b); } NEXT;

L(81): {
		u32 m = *pc++, op = m >> 3 & 7;
		if (m >= 0xc0) {
			u32 b = IMMV(), r = alu_sel(cpu, op, SZ, RV(m & 7), b);
			if (op != CMP) RV(m & 7) = r;
		} else if (op == CMP) {
			u32 a; RetV r_ = E_RD(cpu, pc, m); a = VAL_(r_); pc = PC_(r_);
			u32 b = IMMV();
			alu(cpu, CMP, SZ, a, b);
		} else {
			RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_);
			pc = PC_(r_);
			u32 b = IMMV();
			h->v = alu_sel(cpu, op, SZ, h->v, b);
			COMMIT(h, NB);
		}
	} NEXT;
L(83): {
		u32 m = *pc++, op = m >> 3 & 7;
		if (m >= 0xc0) {
			u32 b = (s8)*pc++;
			if (SZ == 16) b &= 0xffff;
			if (op == CMP) alu(cpu, CMP, SZ, RV(m & 7), b);
			else RV(m & 7) = alu_sel(cpu, op, SZ, RV(m & 7), b);
		} else if (op == CMP) {
			u32 a; RetV r_ = E_RD(cpu, pc, m); u32 b; a = VAL_(r_); pc = PC_(r_);
			b = (s8)*pc++;
			if (SZ == 16) b &= 0xffff;
			alu(cpu, CMP, SZ, a, b);
		} else {
			RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_);
			u32 b;
			pc = PC_(r_);
			b = (s8)*pc++;
			if (SZ == 16) b &= 0xffff;
			h->v = alu_sel(cpu, op, SZ, h->v, b);
			COMMIT(h, NB);
		}
	} NEXT;

#define INCR(n, i) L(n): RV(i) = incdec(cpu, SZ, RV(i), 1); NEXT;
#define DECR(n, i) L(n): RV(i) = incdec(cpu, SZ, RV(i), -1); NEXT;
	INCR(40, 0) INCR(41, 1) INCR(42, 2) INCR(43, 3) INCR(44, 4) INCR(45, 5) INCR(46, 6) INCR(47, 7)
	DECR(48, 0) DECR(49, 1) DECR(4a, 2) DECR(4b, 3) DECR(4c, 4) DECR(4d, 5) DECR(4e, 6) DECR(4f, 7)
#define PUSHR(n, i) L(n): PUSHV(RV(i)); NEXT;
#define POPR(n, i) L(n): { u32 v; POPV(v); RV(i) = v; } NEXT;
	PUSHR(50, 0) PUSHR(51, 1) PUSHR(52, 2) PUSHR(53, 3) PUSHR(54, 4) PUSHR(55, 5) PUSHR(56, 6) PUSHR(57, 7)
	POPR(58, 0) POPR(59, 1) POPR(5a, 2) POPR(5b, 3) POPR(5c, 4) POPR(5d, 5) POPR(5e, 6) POPR(5f, 7)
L(68): { u32 v = IMMV(); PUSHV(v); } NEXT;
L(6a): { u32 v = (s8)*pc++; PUSHV(v); } NEXT;
L(60): pusha(cpu, NB); NEXT;
L(61): popa(cpu, NB); NEXT;

/* segment registers: a 32-bit push moves ESP by 4 and writes 2 bytes */
#define PUSHS(n, i) L(n): { u32 sp_ = R32(SP) - NB; wr16(cpu, &cpu->seg[SS], sp_ & cpu->spm, cpu->seg[i].sel); SPSET(sp_); } NEXT;
#define POPS(n, i) L(n): {							\
		u32 sp_ = R32(SP);						\
		seg_load(cpu, i, rd16(cpu, &cpu->seg[SS], sp_ & cpu->spm));	\
		SPSET(sp_ + NB);						\
		if (i == SS) ONE_MORE();					\
	} NEXT;
	PUSHS(06, ES) PUSHS(0e, CS) PUSHS(16, SS) PUSHS(1e, DS) PUSHS(fa0, FS) PUSHS(fa8, GS)
	POPS(07, ES) POPS(1f, DS) POPS(fa1, FS) POPS(fa9, GS)
L(17): {
		u32 sp_ = R32(SP), mask = cpu->spm;
		seg_load(cpu, SS, rd16(cpu, &cpu->seg[SS], sp_ & mask));
		sp_set(cpu, sp_ + NB, mask);
		ONE_MORE();
		cpu->trap = false;
	} NEXT;

L(62): {
		u32 m = *pc++, a;
		Seg *s;
		if (m >= 0xc0) UD();
		RetV r_ = e_ea(cpu, pc, m, &s); a = VAL_(r_); pc = PC_(r_);
		s32 lo = RDV(cpu, s, a), hi = RDV(cpu, s, a + NB), x = RV(m >> 3 & 7);
		if (SZ == 16) { lo = (s16)lo; hi = (s16)hi; x = (s16)x; }
		if (x < lo || x > hi) raise_(cpu, X_BR, 0);
	} NEXT;
#if SZ == 16
#define IMUL3(a, b) imul16(cpu, a, b)
#else
#define IMUL3(a, b) imul32(cpu, a, b, NULL)
#endif
L(69): { u32 m = *pc++, a; GETE(a); u32 b = IMMV(); RV(m >> 3 & 7) = IMUL3(a, b); } NEXT;
L(6b): { u32 m = *pc++, a; GETE(a); u32 b = (s8)*pc++; RV(m >> 3 & 7) = IMUL3(a, b); } NEXT;
L(faf): { u32 m = *pc++, a; GETE(a); RV(m >> 3 & 7) = IMUL3(RV(m >> 3 & 7), a); } NEXT;
L(6d): ins(cpu, NB); NEXT;
L(6f): outs(cpu, NB); NEXT;

L(87): {
		u32 m = *pc++, g = m >> 3 & 7, t;
		if (m >= 0xc0) { t = RV(m & 7); RV(m & 7) = RV(g); RV(g) = t; }
		else { RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_); pc = PC_(r_); t = h->v; h->v = RV(g); RV(g) = t; COMMIT(h, NB); }
	} NEXT;
L(89): {
		u32 m = *pc++, v = RV(m >> 3 & 7);
		if (m >= 0xc0) RV(m & 7) = v;
		else { RetP r_ = E_WR(cpu, pc, m); PV *h = PTR_(r_); pc = PC_(r_); h->v = v; COMMIT(h, NB); }
	} NEXT;
L(8b): { u32 m = *pc++, v; GETE(v); RV(m >> 3 & 7) = v; } NEXT;
L(8c): {
		u32 m = *pc++, i = m >> 3 & 7;
		if (i > GS) UD();
		if (m >= 0xc0) RV(m & 7) = cpu->seg[i].sel;
		else { RetP r_ = e_wr16(cpu, pc, m); P16 *h = PTR_(r_); pc = PC_(r_); h->v = cpu->seg[i].sel; COMMIT(h, 2); }
	} NEXT;
L(8d): {
		u32 m = *pc++, a;
		Seg *s;
		if (m >= 0xc0) UD();
		RetV r_ = e_ea(cpu, pc, m, &s); a = VAL_(r_); pc = PC_(r_);
		RV(m >> 3 & 7) = a;
	} NEXT;
L(8f): {
		u32 m = *pc++, v, sp0 = R32(SP);
		v = RDV(cpu, &cpu->seg[SS], sp0 & cpu->spm);
		if (m >= 0xc0) { SPSET(sp0 + NB); RV(m & 7) = v; }
		else {		/* the address is formed with SP already moved; undo that if the store may not happen */
			u32 a;
			Seg *s;
			SPSET(sp0 + NB);
			RetV r_ = e_ea(cpu, pc, m, &s); a = VAL_(r_); pc = PC_(r_);
			R32(SP) = sp0;
			PV *h = rw_ptr(cpu, s, a, NB, 0);
			SPSET(sp0 + NB);
			h->v = v;
			COMMIT(h, NB);
		}
	} NEXT;
#define XCHGA(n, i) L(n): { u32 t = RV(i); RV(i) = RV(AX); RV(AX) = t; } NEXT;
	XCHGA(91, 1) XCHGA(92, 2) XCHGA(93, 3) XCHGA(94, 4) XCHGA(95, 5) XCHGA(96, 6) XCHGA(97, 7)
#if SZ == 16
L(98): R16(AX) = (s8)R8(AX); NEXT;
L(99): R16(DX) = (s16)R16(AX) >> 15; NEXT;
#else
L(98): R32(AX) = (s16)R16(AX); NEXT;
L(99): R32(DX) = (s32)R32(AX) >> 31; NEXT;
#endif
L(9a): { u32 o = IMMV(), s = LD16(pc); pc += 2; FARTO(s, o, 1); }
L(ea): { u32 o = IMMV(), s = LD16(pc); pc += 2; FARTO(s, o, 0); }
L(9c): {
		if ((cpu->fl & F_VM) && IOPL_() < 3) GP0();
		u32 f = get_flags(cpu);
		if (SZ == 32) f &= ~(F_RF | F_VM);
		PUSHV(f);
	} NEXT;
L(9d): popf(cpu, NB); IRQ_WINDOW(); if (VNB386_TRAP && (cpu->fl & F_TF)) lim = cpu->lim = NULL; NEXT;
L(a1): { u32 a = moffs(cpu, pc); pc = cpu->pcx; u32 v = RDV(cpu, cpu->segD, a); RV(AX) = v; } NEXT;
L(a3): { u32 a = moffs(cpu, pc); pc = cpu->pcx; WRV(cpu, cpu->segD, a, RV(AX)); } NEXT;
L(a5): STR(movs)(cpu); NEXT;
L(a7): STR(cmps)(cpu); NEXT;
L(ab): STR(stos)(cpu); NEXT;
L(ad): STR(lods)(cpu); NEXT;
L(af): STR(scas)(cpu); NEXT;
#define MOVI(n, i) L(n): RV(i) = LDV(pc); pc += NB; NEXT;
	MOVI(b8, 0) MOVI(b9, 1) MOVI(ba, 2) MOVI(bb, 3) MOVI(bc, 4) MOVI(bd, 5) MOVI(be, 6) MOVI(bf, 7)
L(c7): {
		u32 m = *pc++;
		if (m >= 0xc0) RV(m & 7) = IMMV();
		else { RetP r_ = E_WR(cpu, pc, m); PV *h = PTR_(r_); pc = PC_(r_); h->v = IMMV(); COMMIT(h, NB); }
	} NEXT;

/* shifts: count from imm8, 1, CL */
#define SHGRP(n, cnt_expr) L(n): {						\
		u32 m = *pc++, c;						\
		if (m >= 0xc0) {						\
			c = (cnt_expr) & 31;					\
			if (c) RV(m & 7) = SHV(cpu, m >> 3 & 7, RV(m & 7), c);	\
		} else {							\
			RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_); pc = PC_(r_);		\
			c = (cnt_expr) & 31;					\
			if (c) { h->v = SHV(cpu, m >> 3 & 7, h->v, c); COMMIT(h, NB); }	\
		}								\
	} NEXT;
	SHGRP(c1, *pc++) SHGRP(d1, 1) SHGRP(d3, R8(CX))
#define SHDBL(n, right, cnt_expr) L(n): {					\
		u32 m = *pc++, b = RV(m >> 3 & 7), c;				\
		if (m >= 0xc0) {						\
			c = (cnt_expr) & 31;					\
			if (c) RV(m & 7) = shd(cpu, right, SZ, RV(m & 7), b, c);	\
		} else {							\
			RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_); pc = PC_(r_);		\
			c = (cnt_expr) & 31;					\
			if (c) { h->v = shd(cpu, right, SZ, h->v, b, c); COMMIT(h, NB); }	\
		}								\
	} NEXT;
	SHDBL(fa4, 0, *pc++) SHDBL(fa5, 0, R8(CX)) SHDBL(fac, 1, *pc++) SHDBL(fad, 1, R8(CX))

L(c2): { u32 n = LD16(pc), t; u32 sp_ = R32(SP); t = RDV(cpu, &cpu->seg[SS], sp_ & cpu->spm); SPSET(sp_ + NB + n); JMPTO(t); }
L(c3): { u32 t; POPV(t); JMPTO(t); }
L(c4): L(c5): L(fb2): L(fb4): L(fb5): {
		static const u8 which[8] = { 0, 0, SS, 0, FS, GS, 0, 0 };
		u32 op = pc[-1], m = *pc++, a, sel, v;
		Seg *s;
		if (m >= 0xc0) UD();
		RetV r_ = e_ea(cpu, pc, m, &s); a = VAL_(r_); pc = PC_(r_);
		v = RDV(cpu, s, a);
		sel = rd16(cpu, s, a + NB);
		seg_load(cpu, op == 0xc4 ? ES : op == 0xc5 ? DS : which[op & 7], sel);
		RV(m >> 3 & 7) = v;
	} NEXT;
L(c8): { u32 n = LD16(pc), l = pc[2]; pc += 3; enter(cpu, NB, n, l); } NEXT;
L(c9): {
		u32 bp = R32(BP), v = RDV(cpu, &cpu->seg[SS], bp & cpu->spm);
		SPSET(bp + NB);
		RV(BP) = v;
	} NEXT;
L(ca): { u32 n = LD16(pc); cpu->next_ip = EIP(); if (!far_ret_plain(cpu, NB, n)) far_ret(cpu, NB, n, 0); neip = cpu->next_ip; goto enter_eip; }
L(cb): cpu->next_ip = EIP(); if (!far_ret_plain(cpu, NB, 0)) far_ret(cpu, NB, 0, 0); neip = cpu->next_ip; goto enter_eip;
L(cf): cpu->next_ip = EIP(); if (NB == 2) iret16(cpu); else iret32(cpu); neip = cpu->next_ip; IRQ_WINDOW(); goto enter_eip;

L(e5): { u32 p = *pc++; io_check(cpu, p, NB); RV(AX) = io_in(cpu, p, NB); } NEXT;
L(e7): { u32 p = *pc++; io_check(cpu, p, NB); io_out(cpu, p, RV(AX), NB); } NEXT;
L(ed): { u32 p = R16(DX); io_check(cpu, p, NB); RV(AX) = io_in(cpu, p, NB); } NEXT;
L(ef): { u32 p = R16(DX); io_check(cpu, p, NB); io_out(cpu, p, RV(AX), NB); } NEXT;
#if SZ == 16
#define RELV() (u32)(s16)IMMV()
#else
#define RELV() IMMV()
#endif
L(e8): { u32 d = RELV(), ip = EIP(); PUSHV(ip); JREL(d); }
L(e9): { u32 d = RELV(); JREL(d); }

L(f7): {
		u32 m = *pc++, op = m >> 3 & 7, v;
		if (op == 2 || op == 3) {
			if (m >= 0xc0) RV(m & 7) = op == 2 ? ~(u32)RV(m & 7) : alu(cpu, SUB, SZ, 0, RV(m & 7));
			else {
				RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_);
				pc = PC_(r_);
				h->v = op == 2 ? ~(u32)h->v : alu(cpu, SUB, SZ, 0, h->v);
				COMMIT(h, NB);
			}
			NEXT;
		}
		GETE(v);
		if (op < 2) { u32 b = IMMV(); alu(cpu, AND, SZ, v, b); }
		else MULDIV(cpu, op, v);
	} NEXT;
L(ff): {
		u32 m = *pc++, op = m >> 3 & 7, v;
		switch (op) {
		case 0: case 1:
			if (m >= 0xc0) RV(m & 7) = incdec(cpu, SZ, RV(m & 7), op ? -1 : 1);
			else { RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_); pc = PC_(r_); h->v = incdec(cpu, SZ, h->v, op ? -1 : 1); COMMIT(h, NB); }
			NEXT;
		case 2: GETE(v); { u32 ip = EIP(); PUSHV(ip); } JMPTO(v);
		case 4: GETE(v); JMPTO(v);
		case 6: GETE(v); PUSHV(v); NEXT;
		case 3: case 5: {
			Seg *s;
			u32 a, sel;
			if (m >= 0xc0) UD();
			RetV r_ = e_ea(cpu, pc, m, &s); a = VAL_(r_); pc = PC_(r_);
			v = RDV(cpu, s, a);
			sel = rd16(cpu, s, a + NB);
			FARTO(sel, v, op == 3); }
		default: UD();
		}
	}

/* ---- 0F xx ---- */
L(f00): {
		u32 m = *pc++, op = m >> 3 & 7, v;
		if (!PM_() && (STRICT || op >= 4)) UD();
		if (op < 2) {
			v = cpu->seg[op ? TR : LDT].sel;
			if (m >= 0xc0) RV(m & 7) = v;
			else { RetP r_ = e_wr16(cpu, pc, m); P16 *h = PTR_(r_); pc = PC_(r_); h->v = v; COMMIT(h, 2); }
			NEXT;
		}
		if (op > 5) UD();
		if ((op & 6) == 2 && cpu->cpl) priv_operand(cpu, pc, m);
		if (m >= 0xc0) v = R16(m & 7); else { RetV r_ = e_rd16(cpu, pc, m); v = VAL_(r_); pc = PC_(r_); }
		if (op < 4) seg_load(cpu, op == 2 ? LDT : TR, v);
		else set_zf(cpu, sel_probe(cpu, op, v, NULL));
	} NEXT;
L(f01): {
		u32 m = *pc++, op = m >> 3 & 7, a, v;
		Seg *s;
		if (op == 4) {
			if (m >= 0xc0) RV(m & 7) = cpu->cr0;
			else { RetP r_ = e_wr16(cpu, pc, m); P16 *h = PTR_(r_); pc = PC_(r_); h->v = cpu->cr0; COMMIT(h, 2); }
			if (SZ == 32 && m >= 0xc0) R32(m & 7) &= 0xffff;
			NEXT;
		}
		if (op == 6) {
			if (cpu->cpl) priv_operand(cpu, pc, m);
			if (m >= 0xc0) v = R16(m & 7); else { RetV r_ = e_rd16(cpu, pc, m); v = VAL_(r_); pc = PC_(r_); }
			a = cpu->cr0;
			cpu->cr0 = (a & ~0xeu) | (v & 15);	/* PE can be set, not cleared */
			if ((a ^ cpu->cr0) & CR0_PE) { mode_changed(cpu); lim = NULL; }
			NEXT;
		}
		if (m >= 0xc0 || op == 5) UD();
		RetV r_ = e_ea(cpu, pc, m, &s); a = VAL_(r_); pc = PC_(r_);
		if (op < 2) {
			u32 l = op ? cpu->idt_limit : cpu->gdt_limit, b = op ? cpu->idt_base : cpu->gdt_base;
			rw_slow(cpu, s, a, 2, 0);		/* both parts must be writable before either is written */
			rw_slow(cpu, s, a + 2, 4, 0);
			wr16(cpu, s, a, l);
			wr32(cpu, s, a + 2, b);
			NEXT;
		}
		if (op == 7) {
			if (STRICT && cpu->cpl) GP0();
			a = PAGE(s->base + a);
			Tlb *e = &cpu->tlbs[(a >> 12) & (TLB_N - 1)];
			e->rtag = e->wtag = TAG_NONE;
			e = &cpu->tlbu[(a >> 12) & (TLB_N - 1)];
			e->rtag = e->wtag = TAG_NONE;
			if (cpu->cp_la == a) cpu->cp_la = 1;
			lim = cpu->lim = NULL;
			cpu->l2[L2I(PN(a))].key = 0;
			STK_DROP(cpu);
			dc_flush(cpu);
			NEXT;
		}
		if (cpu->cpl) GP0();
		v = rd16(cpu, s, a);
		a = rd32(cpu, s, a + 2);
		if (SZ == 16) a &= 0xffffff;
		if (op == 2) { cpu->gdt_base = a; cpu->gdt_limit = v; dc_flush(cpu); }
		else { cpu->idt_base = a; cpu->idt_limit = v; }
	} NEXT;
L(f02): L(f03): {
		u32 op = pc[-1], m = *pc++, v, r = 0;
		if (!PM_()) UD();
		if (m >= 0xc0) v = R16(m & 7); else { RetV r_ = e_rd16(cpu, pc, m); v = VAL_(r_); pc = PC_(r_); }
		bool ok = sel_probe(cpu, op, v, &r);
		if (ok) RV(m >> 3 & 7) = r;
		set_zf(cpu, ok);
	} NEXT;
#define CMOV(n, c) L(n): { u32 m = *pc++, v; GETE(v); if (c) RV(m >> 3 & 7) = v; } NEXT;
	CMOV(f40, OF_()) CMOV(f41, !OF_()) CMOV(f42, CF_()) CMOV(f43, !CF_())
	CMOV(f44, ZF_()) CMOV(f45, !ZF_()) CMOV(f46, CF_() || ZF_()) CMOV(f47, !(CF_() || ZF_()))
	CMOV(f48, SF_()) CMOV(f49, !SF_()) CMOV(f4a, PF_(cpu)) CMOV(f4b, !PF_(cpu))
	CMOV(f4c, LT_()) CMOV(f4d, !LT_()) CMOV(f4e, ZF_() || LT_()) CMOV(f4f, !(ZF_() || LT_()))
#define JCCV(n, c) L(n): { u32 d = RELV(); if (c) JREL(d); } NEXT;
	JCCV(f80, OF_()) JCCV(f81, !OF_()) JCCV(f82, CF_()) JCCV(f83, !CF_())
	JCCV(f84, ZF_()) JCCV(f85, !ZF_()) JCCV(f86, CF_() || ZF_()) JCCV(f87, !(CF_() || ZF_()))
	JCCV(f88, SF_()) JCCV(f89, !SF_()) JCCV(f8a, PF_(cpu)) JCCV(f8b, !PF_(cpu))
	JCCV(f8c, LT_()) JCCV(f8d, !LT_()) JCCV(f8e, ZF_() || LT_()) JCCV(f8f, !(ZF_() || LT_()))

/* BT BTS BTR BTC with a register bit number (A3 AB B3 BB): it reaches beyond the operand, signed */
L(fa3): L(fab): L(fb3): L(fbb): {
		u32 op = pc[-1] >> 3 & 3, m = *pc++, n = RV(m >> 3 & 7), v, b, i = n & (SZ - 1);
		if (m >= 0xc0) {
			v = RV(m & 7);
			b = v >> i & 1;
			if (op) RV(m & 7) = op == 1 ? v | 1u << i : op == 2 ? v & ~(1u << i) : v ^ 1u << i;
		} else {
			Seg *s;
			RetV r_ = e_ea(cpu, pc, m, &s); u32 a = VAL_(r_); pc = PC_(r_);
			if (SZ == 16) n = (s16)n;
			a += (u32)((s32)n >> (SZ == 16 ? 4 : 5)) * NB;
			if (!cpu->asz) a &= 0xffff;
			if (!op) b = RDV(cpu, s, a) >> i & 1;
			else {
				PV *h = rw_ptr(cpu, s, a, NB, 1);
				v = h->v;
				b = v >> i & 1;
				h->v = op == 1 ? v | 1u << i : op == 2 ? v & ~(1u << i) : v ^ 1u << i;
				COMMIT(h, NB);
			}
		}
		set_cf(cpu, b);
	} NEXT;
L(fba): {
		u32 m = *pc++, op = m >> 3 & 7, v, b, i;
		if (op < 4) UD();
		op &= 3;
		if (m >= 0xc0) {
			i = *pc++ & (SZ - 1);
			v = RV(m & 7);
			b = v >> i & 1;
			if (op) RV(m & 7) = op == 1 ? v | 1u << i : op == 2 ? v & ~(1u << i) : v ^ 1u << i;
		} else if (!op) {
			RetV r_ = E_RD(cpu, pc, m); v = VAL_(r_); pc = PC_(r_);
			i = *pc++ & (SZ - 1);
			b = v >> i & 1;
		} else {
			RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_);
			pc = PC_(r_);
			i = *pc++ & (SZ - 1);
			v = h->v;
			b = v >> i & 1;
			h->v = op == 1 ? v | 1u << i : op == 2 ? v & ~(1u << i) : v ^ 1u << i;
			COMMIT(h, NB);
		}
		set_cf(cpu, b);
	} NEXT;
L(fbc): { u32 m = *pc++, v; GETE(v); if (v) RV(m >> 3 & 7) = __builtin_ctz(v); set_zf(cpu, !v); } NEXT;
L(fbd): { u32 m = *pc++, v; GETE(v); if (v) RV(m >> 3 & 7) = 31 - __builtin_clz(v); set_zf(cpu, !v); } NEXT;
#define GETB(v)	do { if (m >= 0xc0) v = R8(m & 7); else { RetV r_ = e_rd8(cpu, pc, m); v = VAL_(r_); pc = PC_(r_); } } while (0)
#define GETW(v)	do { if (m >= 0xc0) v = R16(m & 7); else { RetV r_ = e_rd16(cpu, pc, m); v = VAL_(r_); pc = PC_(r_); } } while (0)
L(fb6): { u32 m = *pc++, v; GETB(v); RV(m >> 3 & 7) = v; } NEXT;
L(fb7): { u32 m = *pc++, v; GETW(v); RV(m >> 3 & 7) = v; } NEXT;
L(fbe): { u32 m = *pc++, v; GETB(v); RV(m >> 3 & 7) = (s8)v; } NEXT;
L(fbf): { u32 m = *pc++, v; GETW(v); RV(m >> 3 & 7) = (s16)v; } NEXT;
L(fb1): {	/* CMPXCHG */
		u32 m = *pc++, g = m >> 3 & 7, v;
		if (m >= 0xc0) {
			v = RV(m & 7);
			alu(cpu, CMP, SZ, RV(AX), v);
			if (ZF_()) RV(m & 7) = RV(g); else RV(AX) = v;
		} else {
			RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_);
			pc = PC_(r_);
			v = h->v;
			alu(cpu, CMP, SZ, RV(AX), v);
			if (ZF_()) { h->v = RV(g); COMMIT(h, NB); } else RV(AX) = v;
		}
	} NEXT;
L(fc1): {	/* XADD */
		u32 m = *pc++, g = m >> 3 & 7, v, r;
		if (m >= 0xc0) { v = RV(m & 7); r = alu(cpu, ADD, SZ, v, RV(g)); RV(g) = v; RV(m & 7) = r; }
		else {
			RetP r_ = E_RW(cpu, pc, m); PV *h = PTR_(r_);
			pc = PC_(r_);
			v = h->v;
			h->v = alu(cpu, ADD, SZ, v, RV(g));
			RV(g) = v;
			COMMIT(h, NB);
		}
	} NEXT;
#if SZ == 16
L(fc8): UD();
#else
L(fc8): { u32 i = pc[-1] & 7; R32(i) = __builtin_bswap32(R32(i)); } NEXT;
#endif

#undef NB
#undef RV
#undef E_RD
#undef E_RW
#undef E_WR
#undef RDV
#undef WRV
#undef LDV
#undef STV
#undef PV
#undef SHV
#undef MULDIV
#undef STR
#undef P_
#undef P2_
#undef L
#undef IMMV
#undef PUSHV
#undef POPV
#undef GETE
#undef ALU_EG
#undef ALU_GE
#undef ALU_AI
#undef INCR
#undef DECR
#undef PUSHR
#undef POPR
#undef PUSHS
#undef POPS
#undef IMUL3
#undef XCHGA
#undef MOVI
#undef SHGRP
#undef SHDBL
#undef RELV
#undef CMOV
#undef JCCV
#undef GETB
#undef GETW
#undef SZ
