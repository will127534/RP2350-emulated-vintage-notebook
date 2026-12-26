/* gen.c: makes the test vectors by running single instructions and short sequences on the reference CPU.
 *   gen <group> <out file> [seed]       groups: see the table at the end; README.md says what each covers */
#include "gencore.h"

static const u32 V8[] = { 0, 1, 2, 7, 8, 9, 0xf, 0x10, 0x11, 0x55, 0x7e, 0x7f, 0x80, 0x81, 0xaa, 0xf0, 0xfe, 0xff };
static const u32 V16[] = { 0, 1, 2, 7, 0xf, 0x10, 0x7f, 0x80, 0xff, 0x100, 0x5555, 0x7ffe, 0x7fff, 0x8000, 0x8001, 0xaaaa, 0xff80, 0xfffe, 0xffff };
static const u32 V32[] = { 0, 1, 2, 0xf, 0x10, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x10000, 0x55555555, 0x7ffffffe, 0x7fffffff, 0x80000000, 0x80000001, 0xaaaaaaaa,
	0xffff8000, 0xffffff80, 0xfffffffe, 0xffffffff };
#define N(a) ((int)(sizeof(a) / sizeof(a[0])))
static const u32 *vals(int sz, int *n) { if (sz == 8) { *n = N(V8); return V8; } if (sz == 16) { *n = N(V16); return V16; } *n = N(V32); return V32; }
static void setr(int sz, int r, u32 v)	/* a register of 8/16/32 bits, the rest stays noise */
{
	if (sz == 8) { int sh = r >= 4 ? 8 : 0; r &= 3; V.st.f[r] = (V.st.f[r] & ~(0xffu << sh)) | (v & 0xff) << sh; }
	else if (sz == 16) V.st.f[r] = (V.st.f[r] & 0xffff0000) | (v & 0xffff);
	else V.st.f[r] = v;
}
static u32 tg(int as) { u32 t = TARGET(); return V.e->base[DS] ? t : as == 16 ? 0x9000 + t % 0x2f00 : tgt(t); }
static void fl(u32 set, u32 mask) { V.st.f[F_FL] = (V.st.f[F_FL] & ~mask) | (set & mask); }
static const char *const alu[8] = { "ADD", "OR", "ADC", "SBB", "AND", "SUB", "XOR", "CMP" };
static u32 aluundef(int op) { return op == 1 || op == 4 || op == 6 ? AF : 0; }
static void native(void) { if (V.en == E_P32) V.opt |= O_NATIVE; }

/* ================================================================ arithmetic and logic, on values */
static void alu_ops(int sz, u32 x, u32 y, int cf, int op)
{
	int os = sz == 8 ? 0 : sz, form = R(6), e = R(3) ? E_P32 : E_REAL, r1 = R(8), r2;
	do r2 = R(8); while (r2 == r1);
	if (sz != 8) while (r1 == SP || r2 == SP || r1 == r2) { r1 = R(8); r2 = R(8); }
	int s = sz == 8 ? 0 : 1, sg;
	static const char *const f8[6] = { "%s Eb,Gb", "%s Gb,Eb", "%s AL,Ib", "%s Eb,Ib", "%s Eb,Gb", "%s Eb,Ib" };
	static const char *const fv[6] = { "%s Ev,Gv", "%s Gv,Ev", "%s eAX,Iv", "%s Ev,Iv", "%s Ev,Gv", "%s Ev,Iv" };
	int sx = sz != 8 && y == (u32)(sz == 16 ? (u16)(s8)y : (u32)(s8)y) && (form == 3 || form == 5) && R(2);
	nv(e, sx ? nm("%s Ev,Ib", alu[op]) : nm(s ? fv[form] : f8[form], alu[op]));
	fl(cf ? CF : 0, CF);
	V.undef = aluundef(op);
	pfx(os, 0);
	switch (form) {
	case 0: setr(sz, r1, x); setr(sz, r2, y); b(op << 3 | s); b(0xc0 | r2 << 3 | r1); native(); break;
	case 1: setr(sz, r1, x); setr(sz, r2, y); b(op << 3 | 2 | s); b(0xc0 | r1 << 3 | r2); native(); break;
	case 2: setr(sz, AX, x); b(op << 3 | 4 | s); if (s) iz(sz, y); else b(y); native(); break;
	case 3: setr(sz, r1, x); b(sx ? 0x83 : 0x80 | s); b(0xc0 | op << 3 | r1); if (s && !sx) iz(sz, y); else b(y); native(); break;
	case 4: { int as = V.e->c16 ? 16 : 32; setr(sz, r2, y); b(op << 3 | s); u32 ea = modrm(mdisp(as), r2, tg(as), &sg, 0); patchsz(lin(sg, ea), x, sz / 8); break; }
	case 5: { int as = V.e->c16 ? 16 : 32; b(sx ? 0x83 : 0x80 | s); u32 ea = modrm(mdisp(as), op, tg(as), &sg, 0); if (s && !sx) iz(sz, y); else b(y); patchsz(lin(sg, ea), x, sz / 8); break; }
	}
	go();
}
static void g_alu(void)
{
	static const int szs[3] = { 8, 16, 32 };
	for (int k = 0; k < 3; k++) {
		int n; const u32 *v = vals(szs[k], &n);
		for (int op = 0; op < 8; op++) for (int cf = 0; cf < 2; cf++) {
			for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) for (int t = 0; t < 4; t++) alu_ops(szs[k], v[i], v[j], cf, op);
			for (int i = 0; i < 1500; i++) alu_ops(szs[k], rnd(), rnd(), cf, op);
		}
		/* one operand and TEST XCHG MOV: register and memory */
		static const struct { const char *n; int op, r; u32 undef; } one[] = { { "INC Ex", 0xfe, 0, 0 }, { "DEC Ex", 0xfe, 1, 0 }, { "NOT Ex", 0xf6, 2, 0 }, { "NEG Ex", 0xf6, 3, 0 } };
		int sz = szs[k], s = sz != 8;
		for (int o = 0; o < 4; o++) for (int i = 0; i < n + 60; i++) for (int cf = 0; cf < 2; cf++) for (int mm = 0; mm < 2; mm++) for (int e = E_REAL; e <= E_P32; e += 2) {
			char nn[12]; strcpy(nn, one[o].n); nn[5] = s ? 'v' : 'b';
			nv(e, nn); fl(cf, CF); u32 x = i < n ? v[i] : rnd(); int r = R(8), sg; if (s && r == SP) r = AX;
			int as = V.e->c16 ? 16 : 32;
			pfx(s ? sz : 0, 0); b(one[o].op | s);
			if (mm) { u32 ea = modrm(mdisp(as), one[o].r, tg(as), &sg, 0); patchsz(lin(sg, ea), x, sz / 8); }
			else { b(0xc0 | one[o].r << 3 | r); setr(sz, r, x); native(); }
			go();
			if (s && o < 2 && !mm) { nv(e, o ? "DEC reg" : "INC reg"); fl(cf, CF); setr(sz, r, x); pfx(sz, 0); b(0x40 | o << 3 | r); native(); go(); }
		}
		for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) for (int f = 0; f < 5; f++) {
			static const char *const nt[5] = { "TEST Ex,Gx", "TEST acc,Ix", "TEST Ex,Ix", "XCHG Ex,Gx", "XCHG Ex,Gx" };
			char nn[16]; strcpy(nn, nt[f]); for (char *p = nn; *p; p++) if (*p == 'x') *p = s ? 'v' : 'b';
			nv(R(2) ? E_P32 : E_REAL, nn); int r1 = R(4), r2 = R(4); if (r1 == r2) r2 ^= 1;
			setr(sz, r1, v[i]); setr(sz, r2, v[j]); pfx(s ? sz : 0, 0); if (f < 3) V.undef = AF;
			if (f == 0) { b(0x84 | s); b(0xc0 | r2 << 3 | r1); }
			else if (f == 1) { setr(sz, AX, v[i]); b(0xa8 | s); if (s) iz(sz, v[j]); else b(v[j]); }
			else if (f == 2) { b(0xf6 | s); b(0xc0 | R(2) << 3 | r1); if (s) iz(sz, v[j]); else b(v[j]); if (V.code[V.n - (s ? sz / 8 : 1) - 1] & 8) V.opt |= O_POST486; }
			else { b(0x86 | s); b(0xc0 | r2 << 3 | r1); }
			if (!(V.opt & O_POST486)) native(); else V.opt &= ~O_POST486;	/* F6 /1 is TEST on every x86, though not in the manual */
			go();
		}
	}
	for (int r = 1; r < 8; r++) for (int os = 16; os <= 32; os += 16) for (int e = E_REAL; e <= E_P32; e += 2) for (int i = 0; i < 4; i++) { nv(e, "XCHG eAX,reg"); pfx(os, 0); b(0x90 | r); if (r != SP) native(); go(); }
}
/* ================================================================ shifts and rotates */
static const char *const shn[8] = { "ROL", "ROR", "RCL", "RCR", "SHL", "SHR", "SAL", "SAR" };
static const uint8_t shr_[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
static u32 shundef(int op, int sz, int cnt)
{
	int c = cnt & 31;
	if (!c) return 0;
	u32 u = c != 1 ? OF : 0;
	if (op >= 4) { u |= AF; if (c >= sz && op != 7) u |= c > sz ? CF : 0; }
	return u;
}
static void g_shift(void)
{
	static const int cn[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 40, 48, 63, 64, 127, 128, 255 };
	for (int sz = 8; sz <= 32; sz *= 2) for (int op = 0; op < 8; op++) for (int c = 0; c < N(cn); c++) for (int i = 0; i < 14; i++) for (int cf = 0; cf < 2; cf++) for (int form = 0; form < 3; form++) {
		static const u32 vv[14] = { 0, 1, 0x80, 0x8000, 0x80000000, 0xffffffff, 0x7f7f7f7f, 0x55aa55aa, 0xaa55aa55, 0x01010101, 0xc0c0c0c0, 0x7fffffff };
		if (form == 2 && c > 1) continue;	/* by 1: a few values are enough */
		int s = sz != 8, m = R(3) == 0, sg, r = R(8);
		if (s && (r == SP || r == CX)) r = BX;
		if (!s && (r & 3) == CX) r = R(2) ? BX : 7;
		u32 x = i < 12 ? vv[i] : rnd();
		int cnt = form == 2 ? 1 : cn[c];
		nv(R(2) ? E_P32 : E_REAL, nm("%s %s,%s", shn[op], s ? "Ev" : "Eb", form == 0 ? "Ib" : form == 1 ? "CL" : "1"));
		int as = V.e->c16 ? 16 : 32;
		fl(cf, CF); V.undef = shundef(op, sz, cnt);
		if (form == 1) setr(8, 1, cnt);
		pfx(s ? sz : 0, 0); b((form == 0 ? 0xc0 : form == 1 ? 0xd2 : 0xd0) | s);
		if (m) { u32 ea = modrm(mdisp(as), shr_[op], tg(as), &sg, 0); patchsz(lin(sg, ea), x, sz / 8); }
		else { b(0xc0 | op << 3 | r); setr(sz, r, x); native(); }
		if (form == 0) b(cnt);
		go();
	}
	for (int sz = 16; sz <= 32; sz *= 2) for (int right = 0; right < 2; right++) for (int c = 0; c < N(cn); c++) for (int i = 0; i < 8; i++) for (int j = 0; j < 8; j++) for (int cl = 0; cl < 2; cl++) {
		static const u32 vv[8] = { 0, 1, 0x80008000, 0xffffffff, 0x7fff7fff, 0x12345678 };
		u32 x = i < 6 ? vv[i] : rnd(), y = j < 6 ? vv[j] : rnd();
		int m = R(3) == 0, sg, r1 = R(2) ? AX : SI, r2 = R(2) ? BX : DI, c5 = cn[c] & 31;
		nv(R(2) ? E_P32 : E_REAL, nm("%s Ev,Gv,%s", right ? "SHRD" : "SHLD", cl ? "CL" : "Ib"));
		int as = V.e->c16 ? 16 : 32;
		V.undef = !c5 ? 0 : c5 == 1 ? AF : AF | OF;
		if (c5 > sz) { V.undef = ARITH; V.opt |= O_UNDEF; }
		if (cl) setr(8, 1, cn[c]);
		setr(sz, r2, y); pfx(sz, 0); b(0x0f); b(0xa4 | right << 3 | cl);
		if (m) { u32 ea = modrm(mdisp(as), r2, tg(as), &sg, 0); patchsz(lin(sg, ea), x, sz / 8); }
		else { b(0xc0 | r2 << 3 | r1); setr(sz, r1, x); if (!(V.opt & O_UNDEF)) native(); }
		if (!cl) b(cn[c]);
		go();
	}
}
/* ================================================================ multiply, divide */
static void g_muldiv(void)
{
	const u32 mu = SF | ZF | AF | PF;
	for (int sz = 8; sz <= 32; sz *= 2) {
		int n; const u32 *v = vals(sz, &n); int s = sz != 8;
		for (int op = 4; op <= 7; op++) {
			static const char *const mn[4] = { "MUL", "IMUL", "DIV", "IDIV" };
			for (int i = 0; i < n + 12; i++) for (int j = 0; j < n + 12; j++) for (int h = 0; h < (op < 6 ? 1 : 6); h++) for (int m = 0; m < 2; m++) {
				u32 x = i < n ? v[i] : rnd(), y = j < n ? v[j] : rnd(), hi = 0;
				int sg, r = R(2) ? BX : s ? SI : 7;
				nv(R(2) ? E_P32 : E_REAL, nm("%s %s", mn[op - 4], s ? "Ev" : "Eb"));
				int as = V.e->c16 ? 16 : 32;
				if (op >= 6) switch (h) { case 0: hi = 0; break; case 1: hi = y - 1; break; case 2: hi = y >> 1; break; case 3: hi = 0xffffffff; break; case 4: hi = y; break; default: hi = rnd() % ((y & (sz == 8 ? 255 : sz == 16 ? 0xffff : 0xffffffff)) | 1); }
				if (op == 7 && h == 5 && R(2)) hi = 0u - (rnd() % 3) - 1;
				setr(sz, AX, x);
				if (op >= 6) { if (s) setr(sz, DX, hi); else setr(8, 4, hi); }
				V.undef = op < 6 ? mu : ARITH;
				pfx(s ? sz : 0, 0); b(0xf6 | s);
				if (m) { u32 ea = modrm(mdisp(as), op, tg(as), &sg, 0); patchsz(lin(sg, ea), y, sz / 8); }
				else { b(0xc0 | op << 3 | r); setr(sz, r, y); if (op < 6) native(); }
				go();
				if (last_exc >= 0) continue;
			}
		}
		if (s) for (int i = 0; i < n + 8; i++) for (int j = 0; j < n + 8; j++) for (int f = 0; f < 3; f++) {
			u32 x = i < n ? v[i] : rnd(), y = j < n ? v[j] : rnd();
			int m = R(3) == 0, sg, r1 = R(2) ? AX : DX, r2 = R(2) ? BX : DI;
			static const char *const mn[3] = { "IMUL Gv,Ev", "IMUL Gv,Ev,Iv", "IMUL Gv,Ev,Ib" };
			nv(R(2) ? E_P32 : E_REAL, mn[f]); V.undef = mu; int as = V.e->c16 ? 16 : 32;
			pfx(sz, 0); if (f == 0) { b(0x0f); b(0xaf); setr(sz, r1, y); } else b(f == 1 ? 0x69 : 0x6b);
			if (m) { u32 ea = modrm(mdisp(as), r1, tg(as), &sg, 0); patchsz(lin(sg, ea), x, sz / 8); }
			else { b(0xc0 | r1 << 3 | r2); setr(sz, r2, x); native(); }
			if (f == 1) iz(sz, y); else if (f == 2) b(y);
			go();
		}
	}
	/* divisions that fit, checked on a real CPU too */
	for (int i = 0; i < 12000; i++) {
		int sz = 8 << R(3), sg = R(2), s = sz != 8; u32 mask = sz == 32 ? 0xffffffff : (1u << sz) - 1;
		nv(R(3) ? E_P32 : E_REAL, nm("%s %s", sg ? "IDIV" : "DIV", s ? "Ev" : "Eb"));
		u32 y = rnd() & mask; if (R(3) == 0) y = (y & 15) + 1; if (R(4) == 0) y = (0 - y) & mask; if (!y) y = 1;
		u64 num;
		if (sg) { int64_t dv = sz == 32 ? (s32)y : sz == 16 ? (s16)y : (s8)y, q = (int64_t)(s32)rnd() >> (32 - sz), rr = rnd() % (dv < 0 ? -dv : dv); if (R(4) == 0) q = sz == 8 ? -128 : sz == 16 ? -32768 : -2147483648LL; int64_t p = q * dv; num = p < 0 ? p - rr : p + rr; }
		else num = (u64)(rnd() & mask) * y + rnd() % y;
		if (sz == 8) setr(16, AX, num); else { setr(sz, AX, num); setr(sz, DX, num >> sz); }
		int r = s ? DI : 3; setr(sz, r, y); V.undef = ARITH;
		pfx(s ? sz : 0, 0); b(0xf6 | s); b(0xf0 | sg << 3 | r); native(); go();
	}
}
/* ================================================================ decimal, flags, conversions, small ones */
static void g_bcd(void)
{
	for (int e = E_REAL; e <= E_P32; e += 2) for (int f = 0; f < 4; f++) {
		int cf = f & 1, af = f & 2 ? AF : 0;
		for (int a = 0; a < 256; a++) {
			nv(e, "DAA"); fl(cf | af, CF | AF); setr(8, 0, a); b(0x27); V.undef = OF; native(); go();
			nv(e, "DAS"); fl(cf | af, CF | AF); setr(8, 0, a); b(0x2f); V.undef = OF; native(); go();
			for (int h = 0; h < 4; h++) {
				static const uint8_t hh[4] = { 0, 1, 0x7f, 0xff };
				nv(e, "AAA"); fl(cf | af, CF | AF); setr(16, AX, hh[h] << 8 | a); b(0x37); V.undef = OF | SF | ZF | PF; if (a < 0xfa) native(); go();
				nv(e, "AAS"); fl(cf | af, CF | AF); setr(16, AX, hh[h] << 8 | a); b(0x3f); V.undef = OF | SF | ZF | PF; if (a > 5) native(); go();
			}
		}
	}
	static const uint8_t ib[] = { 10, 0, 1, 2, 7, 8, 16, 100, 127, 128, 255 };
	for (int i = 0; i < N(ib); i++) for (int a = 0; a < 256; a++) {
		nv(R(2) ? E_P32 : E_REAL, "AAM Ib"); setr(8, 0, a); b(0xd4); b(ib[i]); V.undef = OF | AF | CF; if (ib[i]) native(); go();
		for (int h = 0; h < 5; h++) { static const uint8_t hh[5] = { 0, 1, 9, 0x80, 0xff }; nv(R(2) ? E_P32 : E_REAL, "AAD Ib"); setr(16, AX, hh[h] << 8 | a); b(0xd5); b(ib[i]); V.undef = OF | AF | CF; native(); go(); }
	}
}
static const uint8_t arb[5] = { 0, 2, 6, 7, 11 };	/* CF PF ZF SF OF */
static u32 arith5(int i) { u32 f = 0; for (int k = 0; k < 5; k++) if (i >> k & 1) f |= 1u << arb[k]; return f; }
static void g_misc(void)
{
	for (int e = E_REAL; e <= E_P32; e += 2) for (int i = 0; i < 64; i++) {
		u32 f = arith5(i & 31) | (i & 32 ? AF : 0);
		static const struct { const char *n; int op; } fo_[] = { { "CLC", 0xf8 }, { "STC", 0xf9 }, { "CMC", 0xf5 }, { "CLD", 0xfc }, { "STD", 0xfd }, { "LAHF", 0x9f }, { "SALC", 0xd6 }, { "NOP", 0x90 }, { "CLI", 0xfa }, { "STI", 0xfb } };
		for (int k = 0; k < N(fo_); k++) for (int df = 0; df < 2; df++) { nv(e, fo_[k].n); fl(f | (df ? DF : IF), ARITH | DF | IF); b(fo_[k].op); if (k < 7 && k != 3 && k != 4) native(); go(); }
	}
	for (int a = 0; a < 256; a++) for (int e = E_REAL; e <= E_P32; e += 2) { nv(e, "SAHF"); setr(8, 4, a); b(0x9e); native(); go(); }
	for (int e = E_REAL; e <= E_P32; e += 2) for (int os = 16; os <= 32; os += 16) for (int i = 0; i < N(V32); i++) {
		nv(e, "CBW/CWDE"); V.st.f[AX] = V32[i]; pfx(os, 0); b(0x98); native(); go();
		nv(e, "CWD/CDQ"); V.st.f[AX] = V32[i]; pfx(os, 0); b(0x99); native(); go();
		for (int op = 0; op < 4; op++) for (int m = 0; m < 2; m++) for (int k = 0; k < 4; k++) {
			static const char *const mn[4] = { "MOVZX Gv,Eb", "MOVZX Gv,Ew", "MOVSX Gv,Eb", "MOVSX Gv,Ew" };
			nv(e, mn[op]); int r1 = R(8), r2 = R(8), sg, as = V.e->c16 ? 16 : 32; if (r1 == SP) r1 = 0; if (r2 == SP && (op & 1)) r2 = 3;
			setr(op & 1 ? 16 : 8, r2, V32[i]); pfx(os, 0); b(0x0f); b((op & 2 ? 0xbe : 0xb6) | (op & 1));
			if (m) { u32 ea = modrm(mdisp(as), r1, tg(as), &sg, 0); patchsz(lin(sg, ea), V32[i], 2); } else { b(0xc0 | r1 << 3 | r2); native(); }
			go();
		}
	}
	/* conditions: every flag combination */
	for (int e = E_REAL; e <= E_P32; e += 2) for (int i = 0; i < 32; i++) for (int c = 0; c < 16; c++) {
		static const char *const cc[16] = { "O", "NO", "C", "NC", "Z", "NZ", "BE", "A", "S", "NS", "P", "NP", "L", "GE", "LE", "G" };
		u32 f = arith5(i);
		nv(e, nm("J%s Jb", cc[c])); fl(f, ARITH & ~AF); b(0x70 | c); b(rnd()); go();
		for (int os = 16; os <= 32; os += 16) { nv(e, nm("J%s Jv", cc[c])); fl(f, ARITH & ~AF); pfx(os, 0); b(0x0f); b(0x80 | c); iz(os, R(2) ? rnd() : R(0x1000)); go(); }
		nv(e, nm("SET%s Eb", cc[c])); fl(f, ARITH & ~AF); b(0x0f); b(0x90 | c); b(0xc0 | R(8) << 3 | R(8)); native(); go();
		nv(e, nm("SET%s Eb", cc[c])); fl(f, ARITH & ~AF); b(0x0f); b(0x90 | c); { int sg, as = V.e->c16 ? 16 : 32; modrm(mrand(as), R(8), tg(as), &sg, 1 << SP); } go();
	}
	/* loops: counter values, ZF, address size, operand size (EIP truncation), displacement signs */
	for (int e = E_REAL; e <= E_P32; e += 2) for (int op = 0xe0; op <= 0xe3; op++) for (int as = 16; as <= 32; as += 16) for (int os = 16; os <= 32; os += 16) for (int z = 0; z < 2; z++) for (int c = 0; c < 9; c++) for (int k = 0; k < 2; k++) {
		static const u32 cv[9] = { 0, 1, 2, 0xffff, 0x10000, 0x10001, 0x80000000, 0xffffffff, 0xffff0000 };
		static const char *const ln[4] = { "LOOPNE", "LOOPE", "LOOP", "JCXZ" };
		nv(e, ln[op & 3]); V.st.f[CX] = cv[c]; fl(z ? ZF : 0, ZF); pfx(os, as); b(op); b(k ? rnd() | 0x80 : rnd() & 0x7f); go();
	}
	for (int e = E_REAL; e <= E_P32; e += 2) for (int i = 0; i < 300; i++) {	/* XLAT; moffs moves; MOV r,imm */
		int as = R(2) ? 16 : 32, os = R(2) ? 16 : 32, sgp = R(3) ? -1 : (int)R(6), seg = sgp < 0 ? DS : sgp;
		nv(e, "XLAT"); u32 t = tg(as); V.st.f[BX] = t - (V.st.f[AX] & 0xff); if (as == 16) V.st.f[BX] = (V.st.f[BX] & 0xffff) | rnd() << 16;
		if (sgp >= 0) b(segpfx[sgp]); pfx(0, as); b(0xd7); go();
		for (int k = 0; k < 4; k++) {
			static const char *const mn[4] = { "MOV AL,Ob", "MOV eAX,Ov", "MOV Ob,AL", "MOV Ov,eAX" };
			nv(e, mn[k]); if (sgp >= 0) b(segpfx[sgp]); pfx(os, as); b(0xa0 | k); u32 o = tg(as); if (as == 16) w(o); else d(o); patch32(lin(seg, o), rnd()); go();
		}
		nv(e, "MOV reg,Ib"); b(0xb0 | R(8)); b(rnd()); native(); go();
		nv(e, "MOV reg,Iv"); int r = R(8); pfx(os, 0); b(0xb8 | r); iz(os, rnd()); if (r != SP) native(); go();
	}
}
/* ================================================================ bit instructions */
static void g_bit(void)
{
	static const char *const bn[4] = { "BT", "BTS", "BTR", "BTC" };
	const u32 bu = OF | SF | AF | PF;
	for (int e = E_REAL; e <= E_P32; e += 2) for (int os = 16; os <= 32; os += 16) for (int op = 0; op < 4; op++) {
		for (int i = 0; i < 70; i++) for (int im = 0; im < 2; im++) {	/* registers: bit numbers 0..69 and noise */
			int r1 = R(2) ? AX : SI, r2 = R(2) ? DX : BX;
			nv(e, nm("%s Ev,%s", bn[op], im ? "Ib" : "Gv")); V.undef = bu; pfx(os, 0); b(0x0f);
			if (im) { b(0xba); b(0xe0 | op << 3 | r1); b(i < 64 ? i : rnd()); } else { b(0xa3 | op << 3); b(0xc0 | r2 << 3 | r1); setr(os, r2, i < 64 ? i : rnd()); }
			native(); go();
		}
		for (int i = 0; i < 260; i++) {	/* memory: the bit number moves the address, also downwards */
			int as = R(2) ? 16 : 32, sg;
			s32 bit = i < 130 ? i - 65 : i < 200 ? (s32)R(0x8000) - 0x4000 : (s32)R(0x20000) - 0x10000;
			if (os == 16) bit = (s16)bit;
			nv(e, nm("%s Ev,Gv", bn[op])); V.undef = bu; setr(os, DX, bit); pfx(os, as); b(0x0f); b(0xa3 | op << 3);
			u32 bytes = (bit >> (os == 16 ? 4 : 5)) * (os / 8);
			u32 t = 0x4000 + R(0x7000) - bytes; if (as == 16) t &= 0xffff;
			modrm(R(2) ? mdisp(as) : mrand(as), DX, t, &sg, 1 << DX | 1 << SP); go();
		}
		for (int i = 0; i < 80; i++) {
			int as = R(2) ? 16 : 32, sg;
			nv(e, nm("%s Ev,Ib", bn[op])); V.undef = bu; pfx(os, as); b(0x0f); b(0xba); modrm(R(2) ? mdisp(as) : mrand(as), 4 + op, tg(as), &sg, 1 << SP); b(i < 72 ? i : rnd()); go();
		}
	}
	for (int e = E_REAL; e <= E_P32; e += 2) for (int os = 16; os <= 32; os += 16) for (int rev = 0; rev < 2; rev++) for (int i = 0; i < 40 + N(V32); i++) for (int m = 0; m < 2; m++) {
		nv(e, rev ? "BSR Gv,Ev" : "BSF Gv,Ev"); u32 x = i < 32 ? 1u << i : i < 32 + N(V32) ? V32[i - 32] : rnd(); int sg, as = V.e->c16 ? 16 : 32;
		V.undef = OF | SF | AF | PF | CF; pfx(os, 0); b(0x0f); b(0xbc | rev);
		if (m) { u32 ea = modrm(mdisp(as), CX, tg(as), &sg, 0); patch32(lin(sg, ea), x); }
		else { b(0xc8 | DX); V.st.f[DX] = x; if (os == 32 ? x : x & 0xffff) native(); }
		go();
	}
}
/* ================================================================ addressing: every instruction with a ModRM byte */
typedef struct { const char *n; int esc, op, sub, imm, sizes; u32 undef; int memonly, pm; } Op;	/* sub -1: any reg; imm: 1 Ib, 2 Iv; sizes: 1 no size prefix, 3 both */
static Op ops[400]; static int nops;
static void op_(const char *n, int esc, int op, int sub, int imm, int sizes, u32 undef, int memonly, int pm) { Op o = { strdup(n), esc, op, sub, imm, sizes, undef, memonly, pm }; ops[nops++] = o; }
static void mkops(void)
{
	for (int o = 0; o < 8; o++) {
		op_(nm("%s Eb,Gb", alu[o]), 0, o << 3, -1, 0, 1, aluundef(o), 0, 0); op_(nm("%s Ev,Gv", alu[o]), 0, o << 3 | 1, -1, 0, 3, aluundef(o), 0, 0);
		op_(nm("%s Gb,Eb", alu[o]), 0, o << 3 | 2, -1, 0, 1, aluundef(o), 0, 0); op_(nm("%s Gv,Ev", alu[o]), 0, o << 3 | 3, -1, 0, 3, aluundef(o), 0, 0);
		op_(nm("%s Eb,Ib", alu[o]), 0, 0x80, o, 1, 1, aluundef(o), 0, 0); op_(nm("%s Ev,Iv", alu[o]), 0, 0x81, o, 2, 3, aluundef(o), 0, 0);
		op_(nm("%s Eb,Ib (82)", alu[o]), 0, 0x82, o, 1, 1, aluundef(o), 0, 0); op_(nm("%s Ev,Ib", alu[o]), 0, 0x83, o, 1, 3, aluundef(o), 0, 0);
		for (int k = 0; k < 6; k++) {
			static const int so[6] = { 0xc0, 0xc1, 0xd0, 0xd1, 0xd2, 0xd3 };
			op_(nm("%s %s,%s", shn[o], k & 1 ? "Ev" : "Eb", k < 2 ? "Ib" : k < 4 ? "1" : "CL"), 0, so[k], o, k < 2, k & 1 ? 3 : 1, 0x1000000 | o << 8 | (k & 1) << 4 | k >> 1, 0, 0);
		}
	}
	const u32 mu = SF | ZF | AF | PF, bu = OF | SF | AF | PF;
	op_("TEST Eb,Gb", 0, 0x84, -1, 0, 1, AF, 0, 0); op_("TEST Ev,Gv", 0, 0x85, -1, 0, 3, AF, 0, 0); op_("XCHG Eb,Gb", 0, 0x86, -1, 0, 1, 0, 0, 0); op_("XCHG Ev,Gv", 0, 0x87, -1, 0, 3, 0, 0, 0);
	op_("MOV Eb,Gb", 0, 0x88, -1, 0, 1, 0, 0, 0); op_("MOV Ev,Gv", 0, 0x89, -1, 0, 3, 0, 0, 0); op_("MOV Gb,Eb", 0, 0x8a, -1, 0, 1, 0, 0, 0); op_("MOV Gv,Ev", 0, 0x8b, -1, 0, 3, 0, 0, 0);
	op_("MOV Ew,Sw", 0, 0x8c, -1, 0, 3, 0, 0, 0); op_("LEA Gv,M", 0, 0x8d, -1, 0, 3, 0, 1, 0); op_("POP Ev", 0, 0x8f, 0, 0, 3, 0, 0, 0);
	op_("IMUL Gv,Ev,Iv", 0, 0x69, -1, 2, 3, mu, 0, 0); op_("IMUL Gv,Ev,Ib", 0, 0x6b, -1, 1, 3, mu, 0, 0); op_("BOUND Gv,Ma", 0, 0x62, -1, 0, 3, 0, 1, 0); op_("ARPL Ew,Gw", 0, 0x63, -1, 0, 1, 0, 0, 1);
	op_("LES Gv,Mp", 0, 0xc4, -1, 0, 3, 0, 1, 2); op_("LDS Gv,Mp", 0, 0xc5, -1, 0, 3, 0, 1, 2); op_("MOV Eb,Ib", 0, 0xc6, 0, 1, 1, 0, 0, 0); op_("MOV Ev,Iv", 0, 0xc7, 0, 2, 3, 0, 0, 0);
	op_("TEST Eb,Ib", 0, 0xf6, 0, 1, 1, AF, 0, 0); op_("NOT Eb", 0, 0xf6, 2, 0, 1, 0, 0, 0); op_("NEG Eb", 0, 0xf6, 3, 0, 1, 0, 0, 0); op_("MUL Eb", 0, 0xf6, 4, 0, 1, mu, 0, 0); op_("IMUL Eb", 0, 0xf6, 5, 0, 1, mu, 0, 0);
	op_("DIV Eb", 0, 0xf6, 6, 0, 1, ARITH, 0, 0); op_("IDIV Eb", 0, 0xf6, 7, 0, 1, ARITH, 0, 0);
	op_("TEST Ev,Iv", 0, 0xf7, 0, 2, 3, AF, 0, 0); op_("NOT Ev", 0, 0xf7, 2, 0, 3, 0, 0, 0); op_("NEG Ev", 0, 0xf7, 3, 0, 3, 0, 0, 0); op_("MUL Ev", 0, 0xf7, 4, 0, 3, mu, 0, 0); op_("IMUL Ev", 0, 0xf7, 5, 0, 3, mu, 0, 0);
	op_("DIV Ev", 0, 0xf7, 6, 0, 3, ARITH, 0, 0); op_("IDIV Ev", 0, 0xf7, 7, 0, 3, ARITH, 0, 0);
	op_("INC Eb", 0, 0xfe, 0, 0, 1, 0, 0, 0); op_("DEC Eb", 0, 0xfe, 1, 0, 1, 0, 0, 0); op_("INC Ev", 0, 0xff, 0, 0, 3, 0, 0, 0); op_("DEC Ev", 0, 0xff, 1, 0, 3, 0, 0, 0);
	op_("CALL Ev", 0, 0xff, 2, 0, 3, 0, 0, 0); op_("CALL Mp", 0, 0xff, 3, 0, 3, 0, 1, 2); op_("JMP Ev", 0, 0xff, 4, 0, 3, 0, 0, 0); op_("JMP Mp", 0, 0xff, 5, 0, 3, 0, 1, 2); op_("PUSH Ev", 0, 0xff, 6, 0, 3, 0, 0, 0);
	op_("LAR Gv,Ew", 1, 0x02, -1, 0, 3, 0, 0, 1); op_("LSL Gv,Ew", 1, 0x03, -1, 0, 3, 0, 0, 1); op_("SLDT Ew", 1, 0, 0, 0, 3, 0, 0, 1); op_("STR Ew", 1, 0, 1, 0, 3, 0, 0, 1);
	op_("VERR Ew", 1, 0, 4, 0, 1, 0, 0, 1); op_("VERW Ew", 1, 0, 5, 0, 1, 0, 0, 1); op_("SGDT Ms", 1, 1, 0, 0, 3, 0, 1, 0); op_("SIDT Ms", 1, 1, 1, 0, 3, 0, 1, 0); op_("SMSW Ew", 1, 1, 4, 0, 3, 0, 0, 0);
	op_("LLDT Ew", 1, 0, 2, 0, 1, 0, 0, 1); op_("LTR Ew", 1, 0, 3, 0, 1, 0, 0, 1); op_("LMSW Ew", 1, 1, 6, 0, 1, 0, 0, 0); op_("LGDT Ms", 1, 1, 2, 0, 3, 0, 1, 0); op_("LIDT Ms", 1, 1, 3, 0, 3, 0, 1, 0);
	op_("SETcc Eb", 1, 0x95, -1, 0, 1, 0, 0, 0);
	for (int k = 0; k < 4; k++) { static const char *const bn[4] = { "BT", "BTS", "BTR", "BTC" }; op_(nm("%s Ev,Gv", bn[k]), 1, 0xa3 | k << 3, -1, 0, 3, bu, 0, 0); op_(nm("%s Ev,Ib", bn[k]), 1, 0xba, 4 + k, 1, 3, bu, 0, 0); }
	op_("SHLD Ev,Gv,Ib", 1, 0xa4, -1, 1, 3, 0x2000000, 0, 0); op_("SHLD Ev,Gv,CL", 1, 0xa5, -1, 0, 3, 0x2000000, 0, 0); op_("SHRD Ev,Gv,Ib", 1, 0xac, -1, 1, 3, 0x2000000, 0, 0); op_("SHRD Ev,Gv,CL", 1, 0xad, -1, 0, 3, 0x2000000, 0, 0);
	op_("IMUL Gv,Ev", 1, 0xaf, -1, 0, 3, mu, 0, 0); op_("LSS Gv,Mp", 1, 0xb2, -1, 0, 3, 0, 1, 2); op_("LFS Gv,Mp", 1, 0xb4, -1, 0, 3, 0, 1, 2); op_("LGS Gv,Mp", 1, 0xb5, -1, 0, 3, 0, 1, 2);
	op_("MOVZX Gv,Eb", 1, 0xb6, -1, 0, 3, 0, 0, 0); op_("MOVZX Gv,Ew", 1, 0xb7, -1, 0, 3, 0, 0, 0); op_("MOVSX Gv,Eb", 1, 0xbe, -1, 0, 3, 0, 0, 0); op_("MOVSX Gv,Ew", 1, 0xbf, -1, 0, 3, 0, 0, 0);
	op_("BSF Gv,Ev", 1, 0xbc, -1, 0, 3, bu | CF, 0, 0); op_("BSR Gv,Ev", 1, 0xbd, -1, 0, 3, bu | CF, 0, 0);
}
static int devmem;	/* 1: DS and SS are device memory (real mode); 2: the operand's offset lies there (protected mode) */
/* one vector: operation o with memory form m (m.as 0: register rm) in environment e */
static void addr1(const Op *o, int e, int os, M m, int sgp, int lock)
{
	nv(e, o->n);
	if (devmem == 1) V.st.f[F_SEG + DS] = V.st.f[F_SEG + SS] = 0xa000;
	u32 ea = 0; int sg = DS, rg = o->sub < 0 ? (int)R(8) : o->sub, imm = 0;
	if (o->op == 0x8c && !o->esc) rg = R(6);
	if (V.st.f[CX] & 0xe0 && R(2)) V.st.f[CX] &= ~0xe0;
	if (lock) b(0xf0);
	if (sgp >= 0) b(segpfx[sgp]);
	pfx(o->sizes == 3 ? os : 0, m.as);
	if (o->esc) b(0x0f);
	b(o->op == 0x95 && o->esc ? 0x90 | R(16) : o->op);
	int breg = o->esc && (o->op & 0xe7) == 0xa3;	/* bit number in rg: small, or it leaves memory */
	if (breg && rg != SP) V.st.f[rg] = (s32)R(0x2000) - 0x1000;
	if (m.as) ea = modrm(m, rg, devmem == 2 ? 0xa0000 + R(0x8000) : tg(m.as), &sg, 1 << SP | (breg ? 1 << rg : 0)); else b(0xc0 | rg << 3 | m.rm);
	if (sgp >= 0) sg = sgp;
	int osx = o->sizes == 3 ? os : 8;
	if (o->imm == 1) b(imm = R(3) ? R(40) : rnd()); else if (o->imm == 2) iz(os, rnd());
	V.undef = o->undef;
	if (o->undef >> 24 == 1) {	/* shifts: by the count */
		int k = o->undef & 15, cnt = k == 0 ? imm : k == 1 ? 1 : V.st.f[CX] & 0xff;
		V.undef = shundef(o->undef >> 8 & 7, osx, cnt);
	} else if (o->undef >> 24 == 2) {
		int cnt = (o->imm ? imm : (int)V.st.f[CX]) & 31; V.undef = !cnt ? 0 : cnt == 1 ? AF : AF | OF;
		if (cnt > os) { V.undef = ARITH; V.opt |= O_UNDEF; }
	}
	if (m.as) {
		u32 val[2] = { rnd(), rnd() };
		if (R(4) == 0) val[0] &= 0xff;
		if (o->pm == 2) {	/* far pointer: a selector that loads */
			static const int cs_[] = { S_FC, S_C, S_C16 }, ds_[] = { S_FD, S_D, S_E16, S_G };
			int code = o->op == 0xff, prot = V.e->pe && !(V.st.f[F_FL] & VM), sel = !prot ? 0x700 + R(0x700) : ((code ? cs_[R(3)] : ds_[R(4)]) + (V.e->user ? R3 + 3 : 0));
			if (os == 16) val[0] = (val[0] & 0xffff) | sel << 16; else val[1] = (val[1] & 0xffff0000) | sel;
			V.opt |= O_PROBE;
		} else if (o->pm == 1) val[0] = (val[0] & 0xffff0000) | (R(0x40) << 3) | R(8);
		else if (o->op == 0x62 && !o->esc && R(2)) { val[0] = 0x80008000; val[1] = 0x7fffffff; if (os == 16) val[0] = 0x7fff8000; }
		patch(lin(sg, ea), val, 8);
	}
	go();
}
static void g_addr(void)
{
	static const int es[] = { E_REAL, E_P32, E_V86, E_U32, E_P16, E_FLAT };
	mkops();
	/* the complete set of address forms, on five plain instructions */
	static const char *const five[] = { "MOV Gv,Ev", "MOV Eb,Gb", "LEA Gv,M", "ADD Ev,Gv", "TEST Ev,Iv" };
	for (int f = 0; f < 5; f++) {
		const Op *o = ops; while (strcmp(o->n, five[f])) o++;
		for (int k = 0; k < 4; k++) {
			int e = es[k == 3 ? 5 : k];
			for (int sgp = -1; sgp < 6; sgp++) for (int i = 0; i < 24; i++) for (int r = 0; r < 4; r++) addr1(o, e, r & 1 ? 32 : 16, m16(i), sgp, 0);
			for (int i = 0; i < 24; i++) if ((i & 7) != 4) for (int sgp = -1; sgp < 6; sgp++) for (int r = 0; r < 4; r++) addr1(o, e, r & 1 ? 32 : 16, m32(i), sgp, 0);
			for (int i = 0; i < 768; i++) for (int r = 0; r < 2; r++) addr1(o, e, r ? 32 : 16, msib(i >> 8, i & 255), R(2) ? -1 : (int)R(6), 0);
		}
	}
	/* LEA on 32-bit registers can be compared with a real CPU */
	const Op *lea = ops; while (strcmp(lea->n, "LEA Gv,M")) lea++;
	for (int as = 16; as <= 32; as += 16) for (int i = 0; i < 3000; i++) {
		nv(E_P32, "LEA Gv,M"); int os = R(2) ? 16 : 32, sg; M m = i < 768 && as == 32 ? msib(i >> 8, i & 255) : mrand(as);
		int r; do r = R(8); while (r == SP);
		pfx(os, as); b(0x8d); modrm(m, r, rnd(), &sg, 1 << SP); native(); go();
	}
	/* every instruction with every kind of form */
	for (int i = 0; i < nops; i++) {
		const Op *o = &ops[i];
		for (int k = 0; k < 6; k++) for (int os = 16; os <= 32; os += 16) {
			int e = es[k];
			if (o->sizes == 1 && os == 32) continue;
			if (!o->memonly) for (int r = 0; r < 8; r++) { M m = { 0, 0, r, 0 }; addr1(o, e, os, m, -1, 0); addr1(o, e, os, m, -1, 0); }
			else { M m = { 0, 0, (int)R(8), 0 }; if (o->op != 0x8d) addr1(o, e, os, m, -1, 0); }	/* #UD */
			for (int f = 0; f < 24; f++) addr1(o, e, os, m16(f), R(3) ? -1 : (int)R(6), 0);
			for (int f = 0; f < 24; f++) if ((f & 7) != 4) addr1(o, e, os, m32(f), R(3) ? -1 : (int)R(6), 0);
			for (int f = 0; f < 12; f++) addr1(o, e, os, msib(R(3), R(256)), R(3) ? -1 : (int)R(6), 0);
			addr1(o, e, os, msib(0, 0x25), -1, 0); addr1(o, e, os, msib(0, 0x24), -1, 0); addr1(o, e, os, msib(1, 0x65), -1, 0);
		}
	}
	/* on device memory: one access of the operand's size, one write for each read-modify-write */
	devmem = 1;
	for (int i = 0; i < nops; i++) for (int os = 16; os <= 32; os += 16) for (int k = 0; k < 3; k++) if (ops[i].op != 0x8d && ops[i].pm != 2) addr1(&ops[i], E_REAL, os, m16(R(24)), -1, 0);
	devmem = 2;
	for (int i = 0; i < nops; i++) for (int os = 16; os <= 32; os += 16) for (int k = 0; k < 8; k++) if (ops[i].op != 0x8d && ops[i].pm != 2) addr1(&ops[i], k & 1 ? E_U32 : E_P32, os, k & 2 ? mdisp(32) : mrand(32), -1, 0);
	devmem = 0;
	/* LOCK where it is legal */
	static const char *const lk[] = { "ADD Ev,Gv", "OR Eb,Ib", "ADC Ev,Ib", "SBB Eb,Gb", "AND Ev,Iv", "SUB Ev,Gv", "XOR Ev,Gv", "NOT Ev", "NEG Eb", "INC Ev", "DEC Eb", "XCHG Ev,Gv", "BTS Ev,Ib", "BTR Ev,Ib", "BTC Ev,Ib" };
	for (int i = 0; i < N(lk); i++) { const Op *o = ops; while (strcmp(o->n, lk[i])) o++; for (int k = 0; k < 40; k++) addr1(o, es[k % 6], k & 1 ? 32 : 16, mrand(k & 2 ? 32 : 16), -1, 1); }
}
/* ================================================================ stack */
static int senv(int k, int *os)	/* 8 combinations: code 16/32, operand 16/32, stack 16/32 */
{
	*os = k & 1 ? 32 : 16;
	return k & 2 ? E_P32 : E_P16;
}
static void sset(int k)	/* stack size for combination k, SP value variants */
{
	static const u32 spv[] = { 0x1f00, 0x1f00, 0x1f01, 0x1ffe, 0, 1, 2, 3, 4, 8, 0xffff, 0x10, 0xfffe, 0x1003 };
	V.st.f[F_SEG + SS] = k & 4 ? S_S : S_S16;
	u32 sp = spv[R(N(spv))];
	if (k & 4) { if (sp < 0x20 || sp > 0xfff0) sp = 0x1800 + R(64); } else sp |= rnd() << 16;
	V.st.f[SP] = sp;
	V.opt |= O_PROBE;
}
static void g_stack(void)
{
	int os;
	for (int k = 0; k < 8; k++) for (int rep = 0; rep < 14; rep++) {
#define BEG(n) nv(senv(k, &os), n); sset(k); pfx(os, 0)
		for (int r = 0; r < 8; r++) { BEG("PUSH reg"); b(0x50 | r); go(); BEG("POP reg"); b(0x58 | r); go(); }
		static const uint8_t ps[4] = { 0x06, 0x0e, 0x16, 0x1e };
		for (int r = 0; r < 4; r++) { BEG("PUSH ES/CS/SS/DS"); b(ps[r]); go(); }
		BEG("PUSH FS"); b(0x0f); b(0xa0); go(); BEG("PUSH GS"); b(0x0f); b(0xa8); go();
		static const uint8_t pp[5] = { 0x07, 0x17, 0x1f, 0xa1, 0xa9 }; static const char *const pn[5] = { "POP ES", "POP SS", "POP DS", "POP FS", "POP GS" };
		static const int good[] = { S_FD, S_S, S_D, S_E, S_F, S_G, S_S16, S_D16, S_E16, S_G16 };
		for (int r = 0; r < 5; r++) { BEG(pn[r]); if (r > 2) b(0x0f); b(pp[r]); patchsz(B_SS + (k & 4 ? V.st.f[SP] : V.st.f[SP] & 0xffff), good[R(N(good))], 2); go(); }
		BEG("PUSH Iv"); b(0x68); iz(os, rnd()); go(); BEG("PUSH Ib"); b(0x6a); b(rnd()); go(); BEG("PUSHA"); b(0x60); go(); BEG("POPA"); b(0x61); go();
		BEG("PUSHF"); fl(rnd(), ARITH | DF | IF | 0x7000); b(0x9c); go();
		for (int j = 0; j < 4; j++) { BEG("POPF"); u32 f = rnd(); fl(rnd(), ARITH | DF | IF | 0x7000); patch32(B_SS + (k & 4 ? V.st.f[SP] : V.st.f[SP] & 0xffff), f); b(0x9d); go(); }
		for (int l = 0; l < 36; l++) { BEG(l ? "ENTER Iw,n" : "ENTER Iw,0"); b(0xc8); w(R(2) ? R(0x100) : rnd()); b(l < 34 ? l : rnd()); V.st.f[BP] = (k & 4 ? 0 : rnd() << 16) | (0x1c00 + R(64)); go(); }
		for (int j = 0; j < 3; j++) { BEG("LEAVE"); b(0xc9); V.st.f[BP] = (k & 4 ? 0 : rnd() << 16) | (j < 2 ? 0x1000 + R(0x800) : R(16)); go(); }
		BEG("CALL Jv"); b(0xe8); iz(os, rnd()); go(); BEG("CALL Jv"); b(0xe8); iz(os, R(0x1000)); go(); BEG("JMP Jv"); b(0xe9); iz(os, rnd()); go(); BEG("JMP Jb"); b(0xeb); b(rnd()); go();
		BEG("RET"); b(0xc3); go(); BEG("RET Iw"); b(0xc2); w(R(2) ? R(64) : rnd()); go();
		for (int r = 0; r < 8; r++) { BEG("CALL Ev"); b(0xff); b(0xd0 | r); go(); BEG("PUSH Ev"); b(0xff); b(0xf0 | r); go(); BEG("POP Ev"); b(0x8f); b(0xc0 | r); go(); BEG("JMP Ev"); b(0xff); b(0xe0 | r); go(); }
		for (int as = 16; as <= 32; as += 16) for (int f = 0; f < 6; f++) {	/* memory operand; POP with ESP as base uses the new ESP */
			int sg; nv(senv(k, &os), f & 1 ? "PUSH Ev" : "POP Ev"); sset(k); V.st.f[SP] = (V.st.f[SP] & 0xffff0000) | 0x1f00; if (as == 32) V.st.f[SP] &= 0xffff;
			pfx(os, as); b(f & 1 ? 0xff : 0x8f); modrm(as == 32 && f >= 4 ? msib(1 + R(2), 0x24) : mrand(as), f & 1 ? 6 : 0, 0x1f80, &sg, 1 << SP); go();
		}
#undef BEG
	}
	/* real mode, V86: same with their stacks */
	for (int e = 0; e < 2; e++) for (int os = 16; os <= 32; os += 16) for (int rep = 0; rep < 20; rep++) for (int o = 0; o < 26; o++) {
		static const uint8_t oo[26] = { 0x50, 0x54, 0x58, 0x5c, 0x06, 0x0e, 0x16, 0x1e, 0x07, 0x17, 0x1f, 0x60, 0x61, 0x68, 0x6a, 0x9c, 0x9d, 0xc3, 0xc2, 0xc8, 0xc9, 0xe8, 0xcb, 0xca, 0xe9, 0x5d };
		nv(e ? E_V86 : E_REAL, nm("stack op %02X", oo[o])); V.opt |= O_PROBE; pfx(os, 0); b(oo[o]);
		if (rep & 1) V.st.f[SP] = (rnd() << 16) | R(R(2) ? 0x10000 : 9);
		if (oo[o] == 0x68 || oo[o] == 0xe8 || oo[o] == 0xe9) iz(os, rnd()); else if (oo[o] == 0x6a) b(rnd()); else if (oo[o] == 0xc2 || oo[o] == 0xca) w(rnd()); else if (oo[o] == 0xc8) { w(R(200)); b(R(4)); }
		go();
	}
}
/* ================================================================ string instructions */
static void g_string(void)
{
	static const struct { const char *n; int op; } so[] = { { "MOVS", 0xa4 }, { "CMPS", 0xa6 }, { "STOS", 0xaa }, { "LODS", 0xac }, { "SCAS", 0xae }, { "INS", 0x6c }, { "OUTS", 0x6e } };
	static const int es[] = { E_REAL, E_P32, E_P16, E_V86, E_U32 };
	static const u32 cnt[] = { 0, 1, 2, 3, 5, 17 };
	for (int o = 0; o < 7; o++) for (int sz = 1; sz <= 4; sz *= 2) for (int as = 16; as <= 32; as += 16) for (int rp = 0; rp < 3; rp++) for (int df = 0; df < 2; df++) for (int c = 0; c < N(cnt); c++) for (int k = 0; k < 5; k++) for (int var = 0; var < (rp ? 10 : 4); var++) {
		if (!rp && c) continue;
		int wide = so[o].op == 0xa4 || so[o].op == 0xa6 ? 2 : 1;
		int e = es[k], sgp = R(4) ? -1 : (int)R(6), sseg = sgp < 0 ? DS : sgp;
		nv(e, nm("%s%s%s", rp == 0 ? "" : rp == 1 ? "REP " : "REPNE ", so[o].n, sz == 1 ? "B" : sz == 2 ? "W" : "D"));
		if (var >= 4 && (k == 0 || k == 3)) { V.st.f[F_SEG + ES] = 0xd00 + R(0x200); V.st.f[F_SEG + DS] = 0xd00 + R(0x200); }	/* 64K ends inside a page */
		u32 n = cnt[c], hi = as == 16 ? rnd() << 16 : 0;
		u32 si = 0x3000 + R(0x4000), di = 0x9000 + R(0x4000);
		if (var == 1) si = 0x3000 | (0xffc + R(8) - 4 * (df ? 0 : 1));	/* across a page */
		if (var == 2) di = 0x9000 | (0xffc + R(8) - 4);
		if (var == 3) di = si + (s32)R(16) - 8;				/* overlapping */
		if (var == 4 && as == 16) si = df ? R(12) : 0x10000 - 1 - R(12);	/* SI, DI pass 64K */
		if (var == 5 && as == 16) di = df ? R(12) : 0x10000 - 1 - R(12);
		if (as == 16) { si &= 0xffff; di &= 0xffff; }
		V.st.f[SI] = si | hi; V.st.f[DI] = di | hi; V.st.f[CX] = n | (as == 16 ? rnd() << 16 : 0);
		if (so[o].op >= 0x6c && so[o].op <= 0x6e) { V.st.f[DX] = (V.st.f[DX] & 0xffff0000) | R(0x7f0); if (e == E_V86 && var < 8) V.st.f[DX] &= 0xffff07ff; }
		fl(df ? DF : 0, DF);
		if (so[o].op == 0xa6 || so[o].op == 0xae) {	/* equal up to some element, or equal all along, or different at once */
			int stop = R(n + 2); uint8_t a[72], z[72]; int dir = df ? -1 : 1;
			u32 acc = V.st.f[AX];
			for (u32 i = 0; i < n + 1 && i < 18; i++) {
				u32 x = so[o].op == 0xae ? acc : rnd(), y = ((int)i == stop) != (rp == 2) ? x ^ (1u << R(sz * 8)) : x;
				memcpy(a + i * sz, &x, sz); memcpy(z + i * sz, &y, sz);
			}
			for (u32 i = 0; i < (n ? n : 1) && i < 11; i++) {
				if (so[o].op == 0xa6) { u32 s = si + dir * (int)i * sz; if (as == 16) s &= 0xffff; patch(lin(sseg, s), a + i * sz, sz); }
				u32 t = di + dir * (int)i * sz; if (as == 16) t &= 0xffff; patch(lin(ES, t), z + i * sz, sz);
			}
		}
		(void)wide;
		if (rp) b(rp == 1 ? 0xf3 : 0xf2);
		if (sgp >= 0) b(segpfx[sgp]);
		pfx(sz == 1 ? 0 : sz * 8, as); b(so[o].op | (sz != 1)); go();
	}
	/* device memory: element by element, of the instruction's own size */
	for (int o = 0; o < 5; o++) for (int sz = 1; sz <= 4; sz *= 2) for (int rp = 0; rp < 2; rp++) for (int df = 0; df < 2; df++) for (int side = 0; side < 3; side++) {
		nv(E_REAL, nm("%s%s%s device", rp ? "REP " : "", so[o].n, sz == 1 ? "B" : sz == 2 ? "W" : "D"));
		V.st.f[CX] = 5; V.st.f[SI] = 0x100 + R(64); V.st.f[DI] = 0x200 + R(64); fl(df ? DF : 0, DF);
		if (side != 1) V.st.f[F_SEG + ES] = 0xb800; if (side) V.st.f[F_SEG + DS] = 0xa000;
		if (rp) b(0xf3); pfx(sz == 1 ? 0 : sz * 8, 0); b(so[o].op | (sz != 1)); go();
	}
}
/* ================================================================ lazy flags: producer, (something that keeps some flags), consumer */
typedef struct { const char *n; int len; uint8_t c[6]; u32 undef; } Seq;	/* EAX op EBX; in 32-bit code, with 66 for 16-bit */
static void g_pairs(void)
{
	static const Seq prod[] = {
		{ "ADDb", 2, { 0x00, 0xd8 } }, { "ADDv", 2, { 0x01, 0xd8 } }, { "ORb", 2, { 0x08, 0xd8 }, AF }, { "ORv", 2, { 0x09, 0xd8 }, AF }, { "ADCb", 2, { 0x10, 0xd8 } }, { "ADCv", 2, { 0x11, 0xd8 } },
		{ "SBBb", 2, { 0x18, 0xd8 } }, { "SBBv", 2, { 0x19, 0xd8 } }, { "ANDb", 2, { 0x20, 0xd8 }, AF }, { "ANDv", 2, { 0x21, 0xd8 }, AF }, { "SUBb", 2, { 0x28, 0xd8 } }, { "SUBv", 2, { 0x29, 0xd8 } },
		{ "XORb", 2, { 0x30, 0xd8 }, AF }, { "XORv", 2, { 0x31, 0xd8 }, AF }, { "CMPb", 2, { 0x38, 0xd8 } }, { "CMPv", 2, { 0x39, 0xd8 } }, { "TESTb", 2, { 0x84, 0xd8 }, AF }, { "TESTv", 2, { 0x85, 0xd8 }, AF },
		{ "INCb", 2, { 0xfe, 0xc0 } }, { "INCv", 1, { 0x40 } }, { "DECb", 2, { 0xfe, 0xc8 } }, { "DECv", 1, { 0x48 } }, { "NEGb", 2, { 0xf6, 0xd8 } }, { "NEGv", 2, { 0xf7, 0xd8 } },
		{ "ROLv1", 2, { 0xd1, 0xc0 } }, { "RORv1", 2, { 0xd1, 0xc8 } }, { "RCLv1", 2, { 0xd1, 0xd0 } }, { "RCRb1", 2, { 0xd0, 0xd8 } }, { "SHLb1", 2, { 0xd0, 0xe0 }, AF }, { "SHLv1", 2, { 0xd1, 0xe0 }, AF },
		{ "SHRb1", 2, { 0xd0, 0xe8 }, AF }, { "SHRv1", 2, { 0xd1, 0xe8 }, AF }, { "SARb1", 2, { 0xd0, 0xf8 }, AF }, { "SARv1", 2, { 0xd1, 0xf8 }, AF }, { "SHLv5", 3, { 0xc1, 0xe0, 5 }, AF | OF }, { "SHRv5", 3, { 0xc1, 0xe8, 5 }, AF | OF },
		{ "SARv5", 3, { 0xc1, 0xf8, 5 }, AF | OF }, { "SHLv0", 3, { 0xc1, 0xe0, 0 } }, { "SHLvCL", 2, { 0xd3, 0xe0 }, AF | OF }, { "SHLD1", 4, { 0x0f, 0xa4, 0xd8, 1 }, AF }, { "SHRD7", 4, { 0x0f, 0xac, 0xd8, 7 }, AF | OF },
		{ "MULb", 2, { 0xf6, 0xe3 }, SF | ZF | AF | PF }, { "MULv", 2, { 0xf7, 0xe3 }, SF | ZF | AF | PF }, { "IMULb", 2, { 0xf6, 0xeb }, SF | ZF | AF | PF }, { "IMULv", 3, { 0x0f, 0xaf, 0xc3 }, SF | ZF | AF | PF },
		{ "BTv", 3, { 0x0f, 0xa3, 0xd8 }, OF | SF | AF | PF }, { "BSFv", 3, { 0x0f, 0xbc, 0xc3 }, OF | SF | AF | PF | CF }, { "DAA", 1, { 0x27 }, OF }, { "DAS", 1, { 0x2f }, OF }, { "AAA", 1, { 0x37 }, OF | SF | ZF | PF },
		{ "AAS", 1, { 0x3f }, OF | SF | ZF | PF }, { "AAM", 2, { 0xd4, 10 }, OF | AF | CF }, { "AAD", 2, { 0xd5, 10 }, OF | AF | CF }, { "SAHF", 1, { 0x9e } }, { "CMPib", 2, { 0x3c, 0x80 } }, { "SUBvib", 3, { 0x83, 0xe8, 0x7f } },
	};
	static const Seq mid[] = { { "", 0 }, { "INC", 1, { 0x41 } }, { "DEC", 1, { 0x49 } }, { "STC", 1, { 0xf9 } }, { "CLC", 1, { 0xf8 } }, { "CMC", 1, { 0xf5 } }, { "NOT", 2, { 0xf7, 0xd2 } }, { "ROL", 2, { 0xd1, 0xc2 } }, { "RCR", 2, { 0xd1, 0xda } },
		{ "BT", 4, { 0x0f, 0xba, 0xe2, 3 }, OF | SF | AF | PF }, { "SHL0", 3, { 0xc1, 0xe2, 0 } }, { "MOV", 2, { 0x89, 0xd6 } }, { "STD", 1, { 0xfd } } };
	static const Seq cons[] = { { "SETO", 3, { 0x0f, 0x90, 0xc1 } }, { "SETC", 3, { 0x0f, 0x92, 0xc1 } }, { "SETZ", 3, { 0x0f, 0x94, 0xc1 } }, { "SETBE", 3, { 0x0f, 0x96, 0xc1 } }, { "SETS", 3, { 0x0f, 0x98, 0xc1 } }, { "SETP", 3, { 0x0f, 0x9a, 0xc1 } },
		{ "SETL", 3, { 0x0f, 0x9c, 0xc1 } }, { "SETLE", 3, { 0x0f, 0x9e, 0xc1 } }, { "SETNO", 3, { 0x0f, 0x91, 0xc1 } }, { "SETG", 3, { 0x0f, 0x9f, 0xc1 } }, { "JO", 2, { 0x70, 0x10 } }, { "JC", 2, { 0x72, 0x10 } }, { "JZ", 2, { 0x74, 0x10 } }, { "JNZ", 2, { 0x75, 0x10 } }, { "JA", 2, { 0x77, 0x10 } },
		{ "JS", 2, { 0x78, 0x10 } }, { "JP", 2, { 0x7a, 0x10 } }, { "JL", 2, { 0x7c, 0x10 } }, { "JG", 2, { 0x7f, 0x10 } }, { "ADC", 2, { 0x11, 0xc9 } }, { "SBB", 2, { 0x19, 0xc9 } }, { "RCL", 2, { 0xd1, 0xd1 } }, { "RCR", 2, { 0xd1, 0xd9 } },
		{ "LAHF", 1, { 0x9f } }, { "PUSHF", 1, { 0x9c } }, { "SALC", 1, { 0xd6 } }, { "DAA", 1, { 0x27 } }, { "AAS", 1, { 0x3f } }, { "INC", 1, { 0x41 } }, { "LOOPE", 2, { 0xe1, 0x10 } }, { "INTO", 1, { 0xce } }, { "CMC", 1, { 0xf5 } }, { "SHL0", 3, { 0xc1, 0xe1, 0 } } };
	for (int p = 0; p < N(prod); p++) for (int m = 0; m < N(mid); m++) for (int c = 0; c < N(cons); c++) for (int k = 0; k < 4; k++) {
		static const u32 pv[] = { 0, 1, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff, 0x00ff00ff };
		int e = k & 1 ? E_P32 : E_REAL, os = k & 2 ? 16 : 32;
		nv(e, nm("%s;%s%s", prod[p].n, m ? "..;" : "", cons[c].n));
		if (R(3)) V.st.f[AX] = pv[R(N(pv))];
		if (R(3)) V.st.f[BX] = pv[R(N(pv))];
		if (R(8) == 0) V.st.f[BX] = V.st.f[AX];
		pfx(os, 0); for (int i = 0; i < prod[p].len; i++) b(prod[p].c[i]);
		for (int i = 0; i < mid[m].len; i++) b(mid[m].c[i]);
		for (int i = 0; i < cons[c].len; i++) b(cons[c].c[i]);
		V.steps = m ? 3 : 2; if (R(2)) V.opt |= O_SLICE;
		V.undef = prod[p].undef | mid[m].undef;
		if (V.undef && c != 1 && c != 11) { V.opt |= O_UNDEF; }		/* undefined flags may reach the result */
		if (c < 10 || (c >= 19 && c <= 23) || c == 28 || c >= 31) if (!V.undef) native();
		go();
	}
}
/* ================================================================ far transfers, segment loads, gates */
static const uint8_t alltypes[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 };
static int isdata(int t) { return t >= 16 && !(t & 8); }
static int readable(int t) { return t >= 16 && (!(t & 8) || (t & 2)); }
static int conf(int t) { return (t & 0x1c) == 0x1c; }
/* what a 386 does on loading data segment / SS: vector << 16 | error code, or 0 */
static u32 rule_data(int t, int dpl, int p, int sel, int cpl, int ss)
{
	int rpl = sel & 3; u32 gp = 13u << 16 | (sel & 0xfffc);
	if (!(sel & 0xfffc)) return ss ? 13u << 16 : 0;
	if (ss) { if (rpl != cpl || !isdata(t) || !(t & 2) || dpl != cpl) return gp; return p ? 0 : 12u << 16 | (sel & 0xfffc); }
	if (!readable(t)) return gp;
	if (!conf(t) && (rpl > dpl || cpl > dpl)) return gp;
	return p ? 0 : 11u << 16 | (sel & 0xfffc);
}
static u32 rule_code(int t, int dpl, int p, int sel, int cpl)
{
	int rpl = sel & 3; u32 gp = 13u << 16 | (sel & 0xfffc);
	if (!(sel & 0xfffc)) return 13u << 16;
	if (t < 0x18) return gp;
	if (conf(t) ? dpl > cpl : rpl > cpl || dpl != cpl) return gp;
	return p ? 0 : 11u << 16 | (sel & 0xfffc);
}
static void gochk(u32 rule) { V.rule = rule; go(); }	/* run; mark the vector if the reference's exception is not the manual's */
static u64 rdesc(int t, int dpl, int p, u32 base) { return mkdesc(base, R(2) ? 0xfffff : 0xffff, (R(2) ? 0xc000 : 0) | p << 7 | dpl << 5 | t); }
static const int pes[4] = { E_P32, E_U32, E_P16, E_U16 };
static void g_seg(void)
{
	static const uint8_t mv[5] = { ES, SS, DS, FS, GS };
	static const char *const mn[5] = { "MOV ES,Ew", "MOV SS,Ew", "MOV DS,Ew", "MOV FS,Ew", "MOV GS,Ew" };
	static const uint8_t pp[5] = { 0x07, 0x17, 0x1f, 0xa1, 0xa9 }, lp[5] = { 0xc4, 0xb2, 0xc5, 0xb4, 0xb5 };
	for (int k = 0; k < 4; k++) for (int ti = 0; ti < 32; ti++) for (int dpl = 0; dpl < 4; dpl++) for (int p = 0; p < 2; p++) for (int rpl = 0; rpl < 4; rpl++) for (int s = 0; s < 5; s++) for (int how = 0; how < 3; how++) {
		static const char *const ln[5] = { "LES Gv,Mp", "LSS Gv,Mp", "LDS Gv,Mp", "LFS Gv,Mp", "LGS Gv,Mp" };
		int t = alltypes[ti], ldt = R(4) == 0, sel = ldt ? 0xc4 | rpl : S_X | rpl, sg;
		if (how && R(3)) continue;
		nv(pes[k], how == 0 ? mn[s] : how == 1 ? nm("POP %s", s == 0 ? "ES" : s == 1 ? "SS" : s == 2 ? "DS" : s == 3 ? "FS" : "GS") : ln[s]);
		u64 ds = rdesc(t, dpl, p, 0x8000 + R(0x4000)); patchp((ldt ? A_LDT : A_GDT) + (sel & ~7), &ds, 8);
		V.opt |= O_PROBE;
		int os = V.e->c16 ? 16 : 32;
		if (how == 0) { V.st.f[SI] = (rnd() << 16) | sel; b(0x8e); b(0xc6 | mv[s] << 3); }
		else if (how == 1) { patchsz(slin(V.st.f[SP]), sel, 2); if (s > 2) b(0x0f); b(pp[s]); }
		else { if (s != 0 && s != 2) b(0x0f); b(lp[s]); u32 ea = modrm(mdisp(os), DI, tg(os), &sg, 0); patchsz(lin(sg, ea) + os / 8, sel, 2); }
		if (s == 1) V.steps = 1;
		gochk(rule_data(t, dpl, p, sel, V.e->user ? 3 : 0, s == 1));
	}
	/* null, beyond the table, table limits cutting a descriptor, segment registers 1 6 7 */
	for (int k = 0; k < 4; k++) for (int s = 0; s < 8; s++) for (int i = 0; i < 14; i++) for (int m = 0; m < 2; m++) {
		static const int sv[14] = { 0, 1, 2, 3, 0x1f8, 0x1fb, 0x200, 0x203, 0xfff8, 0xffff, 0x104, 0xfc, 0x4, 0x7 };
		nv(pes[k], nm("MOV Sw%d,Ew", s)); V.st.f[SI] = sv[i]; int sg, as = V.e->c16 ? 16 : 32; b(0x8e);
		if (m) { u32 ea = modrm(mdisp(as), s, tg(as), &sg, 0); patchsz(lin(sg, ea), sv[i], 2); } else b(0xc6 | s << 3);
		if (i == 10) V.st.f[F_GDTL] = 0x107;
		V.opt |= O_PROBE; go();
		if (s == DS || s == ES) {	/* the null selector is loaded, then used */
			nv(pes[k], "null segment used"); V.st.f[SI] = i & 3; V.st.f[BX] = 0x3000; b(0x8e); b(0xc6 | s << 3); if (s == ES) b(0x26); b(0x8a); b(V.e->c16 ? 0x07 : 0x03); V.steps = 2; go();
		}
	}
	for (int e = 0; e < 3; e++) for (int s = 0; s < 8; s++) for (int i = 0; i < 60; i++) {	/* real mode and V86 */
		static const int re[3] = { E_REAL, E_V86, E_PGV };
		nv(re[e], nm("MOV Sw%d,Ew", s)); V.st.f[SI] = i < 40 ? R(0x1000) : rnd(); b(0x8e); b(0xc6 | s << 3); V.opt |= O_PROBE; go();
	}
	/* LAR LSL VERR VERW ARPL */
	for (int k = 0; k < 2; k++) for (int t = 0; t < 32; t++) for (int dpl = 0; dpl < 4; dpl++) for (int p = 0; p < 2; p++) for (int rpl = 0; rpl < 4; rpl++) for (int o = 0; o < 4; o++) {
		static const char *const on[4] = { "LAR Gv,Ew", "LSL Gv,Ew", "VERR Ew", "VERW Ew" };
		nv(k ? E_U32 : E_P32, on[o]); int sel = S_X | rpl; gdt(sel, mkdesc(rnd(), rnd() & 0xfffff, (rnd() & 0xf000) | p << 7 | dpl << 5 | t)); V.st.f[SI] = (rnd() << 16) | sel;
		if (o < 2 && t < 16 && ((o ? 0x0a0e : 0x1a3e) >> t & 1) && (k ? 3 : rpl) > dpl) V.why = W_CHECK;	/* the reference looks at DPL for segments only */
		if (o < 2) pfx(R(2) ? 16 : 32, 0);
		b(0x0f); b(o < 2 ? 2 + o : 0); b(o < 2 ? 0xd6 : o == 2 ? 0xe6 : 0xee); go();
		if (t < 4 && dpl < 2) { static const int bad[4] = { 0, 3, 0x200, 0xfffc }; nv(k ? E_U32 : E_P32, on[o]); V.st.f[SI] = bad[t]; b(0x0f); b(o < 2 ? 2 + o : 0); b(o < 2 ? 0xd6 : o == 2 ? 0xe6 : 0xee); go(); }
	}
	for (int i = 0; i < 16; i++) for (int m = 0; m < 2; m++) for (int k = 0; k < 6; k++) {
		static const int ae[6] = { E_P32, E_U32, E_P16, E_U16, E_REAL, E_V86 };
		nv(ae[k], "ARPL Ew,Gw"); int sg, as = V.e->c16 ? 16 : 32; V.st.f[SI] = (rnd() & ~3) | (i & 3); V.st.f[DI] = (rnd() & ~3) | i >> 2; b(0x63);
		if (m) { u32 ea = modrm(mdisp(as), DI, tg(as), &sg, 0); patchsz(lin(sg, ea), V.st.f[SI], 2); } else b(0xfe);
		go();
	}
}
static void farptr(int form, int call, int os, u32 off, int sel)	/* 0: immediate, 1: from memory */
{
	pfx(os, 0);
	if (form) { int sg, as = V.e->c16 ? 16 : 32; b(0xff); u32 ea = modrm(mdisp(as), call ? 3 : 5, tg(as), &sg, 0); uint8_t p[6]; memcpy(p, &off, 4); if (os == 16) { p[2] = sel; p[3] = sel >> 8; } else { p[4] = sel; p[5] = sel >> 8; } patch(lin(sg, ea), p, os == 16 ? 4 : 6); }
	else { b(call ? 0x9a : 0xea); iz(os, off); w(sel); }
}
/* put a stack picture at SS:SP of the current environment */
static void frame(int os, const u32 *v, int n) { for (int i = 0; i < n; i++) patchsz(slin(V.st.f[SP]) + i * os / 8, v[i], os / 8); }
static void g_far(void)
{
	/* real mode, V86 */
	for (int e = 0; e < 2; e++) for (int i = 0; i < 60; i++) for (int os = 16; os <= 32; os += 16) for (int o = 0; o < 7; o++) {
		static const char *const fn[7] = { "JMP Ap", "CALL Ap", "JMP Mp", "CALL Mp", "RETF", "RETF Iw", "IRET" };
		nv(e ? E_V86 : E_REAL, fn[o]); int cs = 0x500 + R(0xb00); u32 off = R(3) ? R(0x1000) : rnd(); V.opt |= O_PROBE;
		if (i & 1) { cs = (B_CS >> 4) + R(0x80); off = R(0x1000); }	/* several steps: into the NOPs */
		if (o < 4) farptr(o >> 1, o & 1, os, off, cs);
		else { u32 f[3] = { off, cs, rnd() }; frame(os, f, 3); pfx(os, 0); b(o == 4 ? 0xcb : o == 5 ? 0xca : 0xcf); if (o == 5) w(R(2) ? R(64) : rnd()); }
		V.steps = 1 + 2 * (i & 1); if (V.steps == 3) { V.opt &= ~O_PROBE; if (off > 0xffff) continue; }
		go();
	}
	/* protected mode: every descriptor type as the target of JMP and CALL */
	for (int k = 0; k < 4; k++) for (int t = 0; t < 32; t++) for (int dpl = 0; dpl < 4; dpl++) for (int p = 0; p < 2; p++) for (int rpl = 0; rpl < 4; rpl++) for (int call = 0; call < 2; call++) for (int st3 = 0; st3 < 2; st3++) {
		if (t == 1 || t == 3) continue;		/* 16-bit TSS: the reference has none */
		int e = pes[k], os = R(2) ? 16 : 32, form = R(2), sel = S_X | rpl, cpl = env[e].user ? 3 : 0;
		nv(e, form ? (call ? "CALL Mp" : "JMP Mp") : (call ? "CALL Ap" : "JMP Ap"));
		u32 rule = rule_code(t, dpl, p, sel, cpl);
		if (t == 4 || t == 12 || (t < 16 && (t & 7) >= 5)) gdt(sel, mkgate(S_FC, 0xc200, p << 7 | dpl << 5 | t, R(3)));
		else if (t == 9 || t == 11) gdt(sel, mkdesc(A_TSSB, 0x67, p << 7 | dpl << 5 | t));
		else gdt(sel, mkdesc(B_CS, R(2) ? 0xfffff : 0xffff, (R(2) ? 0xc000 : 0) | p << 7 | dpl << 5 | t));
		farptr(form, call, os, 0x200 + R(64), sel);
		if (st3) V.steps = 3; else V.opt |= O_PROBE;
		if (t >= 16) gochk(rule); else go();
	}
	for (int k = 0; k < 4; k++) for (int call = 0; call < 2; call++) for (int i = 0; i < 8; i++) { static const int sv[8] = { 0, 3, 0x200, 0xfff8, 0x4, 0x104, 0x1fc, 0x7 }; nv(pes[k], call ? "CALL Ap" : "JMP Ap"); farptr(0, call, 32, 0x200, sv[i]); go(); }
	/* call gates: 16 and 32-bit, target ring and kind, parameters, 16/32-bit inner stack */
	for (int e = 0; e < 4; e++) for (int g32 = 0; g32 < 2; g32++) for (int tdpl = 0; tdpl < 4; tdpl++) for (int kind = 0; kind < 6; kind++) for (int cnt = 0; cnt < 32; cnt += cnt < 3 ? 1 : cnt == 3 ? 4 : 24) for (int gdpl = 0; gdpl < 4; gdpl += 3) for (int call = 0; call < 2; call++) for (int var = 0; var < 4; var++) {
		if (cnt > 3 && var > 1) continue;
		nv(pes[e], call ? "CALL gate" : "JMP gate");
		static const uint8_t kt[6] = { 0x1b, 0x1f, 0x13, 0x1b, 0x1b, 0x1b };	/* code, conforming, data, not present, 16-bit, null selector */
		int sel = S_X | (var & 1 ? 0 : V.e->user ? 3 : 0), csel = S_Y | (var >> 1 ? 3 : 0);
		if (kind == 5) csel = var;
		gdt(S_Y, mkdesc(kind == 4 ? B_CS : 0, 0xfffff, (kind == 4 ? 0x8000 : 0xc000) | (kind == 3 ? 0 : 0x80) | tdpl << 5 | kt[kind]));
		gdt(S_X, mkgate(csel, kind == 4 ? 0x300 : 0x1234c300, 0x80 | gdpl << 5 | (g32 ? 12 : 4), cnt));
		if (kind != 4) { u32 o = 0xc300; gdt(S_X, mkgate(csel, o, 0x80 | gdpl << 5 | (g32 ? 12 : 4), cnt)); }
		if (var == 3 && tdpl == 0) { u32 v = S_S16; patchp(A_TSS + 8, &v, 4); }
		if (var == 1) V.steps = 3; else V.opt |= O_PROBE;
		farptr(R(2), call, R(2) ? 16 : 32, rnd(), sel);
		{	/* the manual's order: gate privilege, target selector, its type, its privilege, its present bit */
			int cpl = V.e->user ? 3 : 0, eff = (sel & 3) > cpl ? sel & 3 : cpl, dplt = tdpl; u32 g = 13u << 16;
			V.rule = eff > gdpl ? g | (sel & ~3) : kind == 5 ? g : kind == 2 ? g | S_Y : (kind == 1 || call ? dplt > cpl : dplt != cpl) ? g | S_Y : kind == 3 ? 11u << 16 | S_Y : 0;
			V.why = W_ORDER;
		}
		go();
	}
	/* inner stack segments that are wrong */
	for (int t = 0; t < 32; t++) for (int p = 0; p < 2; p++) for (int dpl = 0; dpl < 4; dpl += 3) for (int s = 0; s < 3; s++) for (int in = 0; in < 2; in++) {
		nv(E_U32, in ? "INT gate, bad inner SS" : "CALL gate, bad inner SS"); u32 v = s == 0 ? S_Z : s == 1 ? S_Z | 3 : 0;
		if (t < 16 && s != 0) continue;
		patchp(A_TSS + 8, &v, 4); gdt(S_Z, mkdesc(B_SS, 0xfffff, 0xc000 | p << 7 | dpl << 5 | t));
		if (in) { b(0xcd); b(0x30); } else { gdt(S_X, mkgate(S_FC, 0xc300, 0xec, 1)); farptr(0, 1, 32, 0, S_X | 3); }
		V.opt |= O_PROBE; go();
	}
	/* RETF, IRET in protected mode: code descriptor x privilege x outer stack */
	for (int k = 0; k < 4; k++) for (int o = 0; o < 3; o++) for (int t = 16; t < 32; t++) for (int dpl = 0; dpl < 4; dpl++) for (int rpl = 0; rpl < 4; rpl++) for (int p = 0; p < 2; p++) for (int var = 0; var < 3; var++) {
		static const char *const rn[3] = { "RETF", "RETF Iw", "IRET" };
		nv(pes[k], rn[o]); int os = R(2) ? 16 : 32, ib = o == 1 ? 4 * R(4) : 0;
		if (!p && var) continue;
		gdt(S_Y, mkdesc(R(2) ? B_CS : 0x4000, R(2) ? 0xfffff : 0xffff, (R(2) ? 0xc000 : 0) | p << 7 | dpl << 5 | t));
		int ssd = var == 1 ? (int)R(4) : rpl; gdt(S_Z, mkdesc(B_SS, 0xfffff, (R(2) ? 0xc000 : 0x8000) | (R(8) ? 0x80 : 0) | ssd << 5 | (var == 2 ? (int)R(32) : 0x13)));
		u32 f[12] = { 0x200 + R(64), S_Y | rpl | rnd() << 16 }; int n = 2;
		if (o == 2) f[n++] = (rnd() & 0x3cd7) | 2 | (R(8) ? 0 : 0);
		n += ib / (os / 8); f[n++] = 0x1800 + R(64); f[n++] = S_Z | (var == 1 && R(3) == 0 ? (int)R(4) : rpl);
		if (os == 16) f[1] = S_Y | rpl;
		frame(os, f, n); pfx(os, 0); b(o == 0 ? 0xcb : o == 1 ? 0xca : 0xcf); if (o == 1) w(ib);
		/* DS..GS with a ring 0 descriptor must be cleared on the way out: half of the time they are of ring 3 */
		if (R(2)) for (int i = 0; i < 6; i++) if (i != SS && i != CS && R(2)) V.st.f[F_SEG + i] = S_FD | R3 | 3;
		if (var == 0 && R(2)) V.steps = 3; else V.opt |= O_PROBE;
		go();
	}
	for (int k = 0; k < 4; k++) for (int o = 0; o < 2; o++) for (int i = 0; i < 8; i++) { static const int sv[8] = { 0, 3, 0x200, 0xfff8, 0x4, 0x104, 0x1fc, 0x7 }; nv(pes[k], o ? "IRET" : "RETF"); u32 f[3] = { 0x200, sv[i], 2 }; frame(32, f, 3); pfx(32, 0); b(o ? 0xcf : 0xcb); go(); }
	/* task switches: 32-bit TSS, by JMP, CALL, task gate, INT; bad selectors inside; IRET with NT */
	for (int e = 0; e < 2; e++) for (int i = 0; i < 400; i++) {
		nv(e ? E_U32 : E_P32, i % 5 == 4 ? "IRET (NT)" : i % 5 == 3 ? "INT Ib (task gate)" : i % 5 == 2 ? "CALL task gate" : i % 5 ? "CALL TSS" : "JMP TSS");
		int kind = i % 5, busy = kind == 4, dpl = R(4) ? 3 : 0; if (R(12) == 0) busy ^= 1;
		gdt(S_TSSB, mkdesc(A_TSSB, R(16) ? 0x67 : 0x40, (R(12) ? 0x80 : 0) | dpl << 5 | (busy ? 0xb : 9)));
		if (img[A_TSSB] == 0 && (V.p[V.np - 1].b[0] != 0x67 || !(V.p[V.np - 1].b[5] & 0x80) || (busy != (kind == 4)))) V.why = W_TSS;
		if (R(3) == 0) { V.why = W_TSS; int which = R(7); static const int bad[] = { 0, 3, S_X, 0x200, S_C, S_D, S_CONF, S_FD | R3 | 3 }; u32 v = bad[R(N(bad))]; patchp(A_TSSB + 0x48 + which * 4, &v, 4); gdt(S_X, rdesc(R(32), R(4), R(2), 0x9000)); }
		if (R(4) == 0) { u32 v = (rnd() & 0x7fd7) | 2; patchp(A_TSSB + 0x24, &v, 4); }
		if (kind == 0 || kind == 1) farptr(R(2), kind, 32, rnd(), S_TSSB | (R(4) ? 0 : R(4)));
		else if (kind == 2) { gdt(S_X, mkgate(S_TSSB, 0, 0x85 | dpl << 5, 0)); farptr(0, 1, 32, 0, S_X); }
		else if (kind == 3) { idt(0x31, mkgate(S_TSSB, 0, 0x85 | dpl << 5, 0)); b(0xcd); b(0x31); }
		else { u32 v = S_TSSB; patchp(A_TSS, &v, 4); fl(NT, NT); b(0xcf); }
		if (R(3) == 0) V.steps = 2; else V.opt |= O_PROBE;
		go();
	}
}
/* ================================================================ interrupts, exceptions, IRET */
static void g_int(void)
{
	for (int e = E_REAL; e <= E_V86; e++) for (int n = 0; n < 256; n++) { nv(e, "INT Ib"); b(0xcd); b(n); if (n & 1) V.steps = 3; else V.opt |= O_PROBE; go(); }
	/* a gate of every type and privilege, target of every kind, from ring 0, ring 3, 16-bit code, V86; by INT, INT3, INTO, a fault with error code, BOUND, an interrupt */
	static const int es[5] = { E_P32, E_U32, E_P16, E_U16, E_V86 };
	for (int k = 0; k < 5; k++) for (int gt = 0; gt < 16; gt++) for (int gd = 0; gd < 4; gd += 3) for (int gp = 0; gp < 2; gp++) for (int tk = 0; tk < 10; tk++) for (int how = 0; how < 6; how++) {
		static const char *const hn[6] = { "INT Ib (gate)", "INT3 (gate)", "INTO (gate)", "#GP (gate)", "#UD (gate)", "external interrupt (gate)" };
		static const uint8_t hv[6] = { 0x40, 3, 4, 13, 6, 0x60 };
		if (!gp && tk) continue;
		if (gt != 6 && gt != 7 && gt != 14 && gt != 15 && tk > 1) continue;
		if (gt == 5) continue;	/* task gates: g_far */
		nv(es[k], hn[how]);
		static const uint8_t tt[10] = { 0x1b, 0x1b, 0x1f, 0x1b, 0x1b, 0x13, 0x1b, 0x1f, 0x09, 0x1b }, td[10] = { 0, 3, 0, 1, 2, 0, 0, 3, 0, 0 };	/* 6: not present, 9: 16-bit code */
		gdt(S_Y, mkdesc(tk == 9 ? B_CS : 0, 0xfffff, (tk == 9 ? 0x8000 : 0xc000) | (tk == 6 ? 0 : 0x80) | (tk == 6 && es[k] != E_V86 ? (int)R(4) : td[tk]) << 5 | tt[tk]));
		idt(hv[how], mkgate(S_Y | (R(2) ? 3 : 0), tk == 9 ? 0x300 : 0xc300, gp << 7 | gd << 5 | gt, 0));
		if (tk == 0 && R(2)) idt(hv[how], mkgate(R(2) ? 0 : 0x200, 0xc300, gp << 7 | gd << 5 | gt, 0));
		if (R(4) == 0) fl(rnd(), DF | NT | TF);
		if (R(4) == 0) V.st.f[F_FL] ^= IF * (how != 5);
		switch (how) {
		case 0: b(0xcd); b(0x40); break;
		case 1: b(0xcc); break;
		case 2: b(0xce); fl(R(8) ? OF : 0, OF); break;
		case 3: V.st.f[SI] = 0xfff8 | R(4); if (es[k] == E_V86) { b(0x0f); b(0x22); b(0xc0); } else { b(0x8e); b(0xde); } break;
		case 4: b(0x0f); b(0x0b); break;
		case 5: b(0x90); V.opt |= O_IRQ; V.irq = 0x60; break;
		}
		if (R(4) == 0) V.steps = 2; else V.opt |= O_PROBE;
		go();
	}
	/* vectors at and past the end of the IDT */
	for (int e = E_REAL; e <= E_V86; e++) for (int n = 0x3c; n < 0x44; n++) for (int l = 0; l < 3; l++) { nv(e, "INT Ib (IDT limit)"); V.st.f[F_IDTL] = 0x1ff + l * 7; b(0xcd); b(n); go(); }
	/* BOUND */
	for (int e = E_REAL; e <= E_P32; e += 2) for (int os = 16; os <= 32; os += 16) for (int i = 0; i < 7; i++) for (int j = 0; j < 7; j++) for (int l = 0; l < 7; l++) {
		static const u32 bv[7] = { 0, 1, 0x7fff, 0x8000, 0xffffffff, 0x80000000, 0x7fffffff };
		nv(e, "BOUND Gv,Ma"); int sg, as = V.e->c16 ? 16 : 32; V.st.f[CX] = bv[i]; pfx(os, 0); b(0x62); u32 ea = modrm(mdisp(as), CX, tg(as), &sg, 0); patchsz(lin(sg, ea), bv[j], os / 8); patchsz(lin(sg, ea) + os / 8, bv[l], os / 8); go();
	}
	/* IRET: flag images against CPL and IOPL; to outer rings; to V86 */
	for (int e = E_REAL; e <= E_V86; e++) for (int os = 16; os <= 32; os += 16) for (int iopl = 0; iopl < 4; iopl++) for (int i = 0; i < 40; i++) {
		if (e == E_FLAT) continue;
		nv(e, "IRET (flags)"); fl(iopl << 12 | (R(2) ? IF : 0), 0x3000 | IF);
		u32 f[3] = { 0x200, V.st.f[F_SEG + CS], i < 24 ? (1u << (i % 24)) | 2 : rnd() & ~VM }; if (R(2) && e != E_V86 && e != E_REAL) f[2] &= ~NT;
		if (e != E_REAL && e != E_V86) f[2] &= ~VM;
		frame(os, f, 3); pfx(os, 0); b(0xcf); go();
		nv(e, "POPF (flags)"); fl(iopl << 12 | (R(2) ? IF : 0), 0x3000 | IF); f[0] = i < 24 ? 1u << i : rnd(); frame(os, f, 1); pfx(os, 0); b(0x9d); go();
		nv(e, "PUSHF (flags)"); fl(iopl << 12 | rnd() % 0x1000, 0x3000 | ARITH | DF | IF); pfx(os, 0); b(0x9c); go();
	}
	for (int cpl = 0; cpl < 2; cpl++) for (int i = 0; i < 300; i++) {	/* ring 0 -> V86 (ring 3 cannot) */
		nv(cpl ? E_U32 : R(2) ? E_P32 : E_FLAT, "IRET to V86"); u32 f[9] = { R(4) ? R(0x1000) : rnd(), 0x500 + R(0xb00), (rnd() & 0x7fd7) | VM | 2 | (R(2) ? 0x3000 : 0), R(4) ? 0x1f00 + R(64) : rnd(), 0x700, 0x600 + R(0x900), 0x600 + R(0x900), 0x600 + R(0x900), 0x600 + R(0x900) };
		f[2] &= ~NT; frame(32, f, 9); b(0xcf); if (R(3) == 0) V.steps = 2; else V.opt |= O_PROBE; go();
	}
}
/* ================================================================ system instructions */
static void g_sys(void)
{
	static const int es[] = { E_REAL, E_P32, E_U32, E_P16, E_V86, E_PG, E_PGU };
	for (int k = 0; k < N(es); k++) for (int rep = 0; rep < 12; rep++) {
		int e = es[k], sg, os = rep & 1 ? 32 : 16, as = rep & 2 ? 32 : 16; uint8_t t[6];
#define B2(n, a, c) nv(e, n); pfx(os, 0); b(0x0f); b(a); b(c)
		for (int g = 0; g < 2; g++) {	/* LGDT LIDT, then store back */
			nv(e, g ? "LIDT Ms" : "LGDT Ms"); pfx(os, as); b(0x0f); b(0x01); u32 ea = modrm(mdisp(as), 2 + g, tg(as), &sg, 0); for (int i = 0; i < 6; i++) t[i] = rnd(); patch(lin(sg, ea), t, 6); go();
			nv(e, g ? "SIDT Ms" : "SGDT Ms"); V.st.f[g ? F_IDTB : F_GDTB] |= g && !(e == E_REAL || e == E_U32 || e == E_PGU || e == E_V86) ? 0x12000000 : 0; pfx(os, as); b(0x0f); b(0x01); modrm(mdisp(as), g, tg(as), &sg, 0); go();
			nv(e, g ? "LIDT reg" : "LGDT reg"); b(0x0f); b(0x01); b(0xd0 | g << 3 | R(8)); go();
		}
		for (int r = 0; r < 8; r++) { B2("SMSW Ew", 0x01, 0xe0 | r); go(); B2("LMSW Ew", 0x01, 0xf0 | r); V.st.f[r] = (V.st.f[r] & ~15) | R(16); if (V.e->pe == 0) V.st.f[r] &= ~1; go(); }
		static const uint8_t crs[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
		for (int c = 0; c < 8; c++) { nv(e, nm("MOV Rd,CR%d", c)); V.st.f[F_CR2] = rnd(); b(0x0f); b(0x20); b(0xc0 | crs[c] << 3 | R(8)); go(); }
		nv(e, "MOV CR2,Rd"); b(0x0f); b(0x22); b(0xd0 | R(8)); go();
		nv(e, "MOV CR3,Rd"); { int r = R(3); V.st.f[r] = A_PD | (rnd() & 0xfff); b(0x0f); b(0x22); b(0xd8 | r); } go();
		nv(e, "MOV CR0,Rd"); { int r = R(3); V.st.f[r] = (V.st.f[F_CR0] & 0x80000001) | (rnd() & 0x7ffffffe & (rep & 4 ? ~0u : 0x1e)); b(0x0f); b(0x22); b(0xc0 | r); } go();
		for (int c = 1; c < 8; c++) if (c != 2 && c != 3) { nv(e, nm("MOV CR%d,Rd", c)); b(0x0f); b(0x22); b(0xc0 | c << 3 | R(8)); go(); }
		for (int c = 0; c < 8; c++) { nv(e, nm("MOV DR%d,Rd;MOV Rd,DR", c)); b(0x0f); b(0x23); b(0xc0 | c << 3 | R(4)); b(0x0f); b(0x21); b(0xc0 | c << 3 | 6); V.steps = 2; go(); nv(e, nm("MOV Rd,DR%d", c)); b(0x0f); b(0x21); b(0xc0 | c << 3 | R(8)); go(); }
		nv(e, "CLTS"); V.st.f[F_CR0] |= 8 | R(2) * 2; b(0x0f); b(0x06); go();
		nv(e, "HLT"); b(0xf4); V.steps = 1 + rep % 3; if (rep % 4 == 3) V.opt |= O_SLICE; go();
		nv(e, "CLI"); b(0xfa); fl(rep & 1 ? IF : 0, IF); go(); nv(e, "STI"); b(0xfb); fl(rep & 1 ? IF : 0, IF); go();
		B2("SLDT Ew", 0x00, 0xc0 | R(8)); go(); B2("STR Ew", 0x00, 0xc8 | R(8)); go();
	}
	/* LLDT, LTR: every descriptor type */
	for (int k = 0; k < 2; k++) for (int t = 0; t < 32; t++) for (int p = 0; p < 2; p++) for (int dpl = 0; dpl < 4; dpl += 3) for (int r = 0; r < 4; r++) for (int o = 0; o < 2; o++) {
		nv(k ? E_U32 : E_P32, o ? "LTR Ew" : "LLDT Ew"); int sel = r == 3 ? (int)R(4) : S_X | r | (R(6) == 0 ? 4 : 0); V.st.f[SI] = (rnd() << 16) | sel;
		gdt(S_X, mkdesc(o ? A_TSS : A_LDT, 0xff, p << 7 | dpl << 5 | t)); b(0x0f); b(0x00); b(o ? 0xde : 0xd6);
		if (!o && t == 2 && p && R(2)) { b(0x8e); b(0xde + 0); V.steps = 1; }
		go();
	}
	/* leaving and entering protected mode, step by step; segments keep their hidden part */
	for (int i = 0; i < 200; i++) {
		int n = 1 + i % 5;
		nv(E_REAL, "enter protected mode"); V.st.f[F_GDTB] = A_GDT; V.st.f[F_GDTL] = GDT_LIM; V.st.f[F_IDTB] = A_IDT; V.st.f[F_IDTL] = 0x7ff; V.st.f[AX] = 1; V.st.f[BX] = S_D16; fl(0, IF);
		if (i & 1) { b(0x0f); b(0x22); b(0xc0); } else { b(0x0f); b(0x01); b(0xf0); }
		if (i & 2) { b(0xea); w(0x100 + V.n + 4); w(S_C16); } else { b(0x66); b(0xea); d(0x100 + V.n + 6); w(S_C); }
		b(0x8e); b(0xdb); b(0x8e); b(0xd3); b(0x50); V.steps = n; if (R(2)) V.opt |= O_SLICE; V.opt |= O_PROBE; go();
		nv(E_P16, "leave protected mode"); V.st.f[AX] = 0; V.st.f[BX] = 0x900; fl(0, IF); if (i & 1) V.st.f[F_SEG + DS] = S_D;
		b(0x0f); b(0x22); b(0xc0); b(0xa1); w(0x3000); b(0xea); w(0x100 + V.n + 4); w(B_CS >> 4); b(0x8e); b(0xdb); b(0x50); V.steps = n; if (R(2)) V.opt |= O_SLICE; V.opt |= O_PROBE; go();
		nv(E_P32, "paging on"); V.st.f[AX] = 0x80000001; V.st.f[BX] = A_PD; b(0x0f); b(0x22); b(0xdb); b(0x0f); b(0x22); b(0xc0); b(0xa1); d(0x3000); b(0xa3); d(0x3010); b(0x50); V.steps = n; if (R(2)) V.opt |= O_SLICE; go();
	}
	/* the I/O permission bitmap, and IOPL */
	for (int k = 0; k < 6; k++) for (int iopl = 0; iopl < 4; iopl++) for (int o = 0; o < 6; o++) for (int i = 0; i < 40; i++) {
		static const int ie[6] = { E_P32, E_U32, E_V86, E_REAL, E_U16, E_PGU };
		static const uint8_t oo[6] = { 0xec, 0xed, 0xee, 0xef, 0xe4, 0xe7 };
		static const char *const on[6] = { "IN AL,DX", "IN eAX,DX", "OUT DX,AL", "OUT DX,eAX", "IN AL,Ib", "OUT Ib,eAX" };
		int os = R(2) ? 16 : 32; nv(ie[k], on[o]); fl(iopl << 12, 0x3000);
		V.st.f[DX] = (rnd() << 16) | (i < 30 ? R(0x800) : 0x7f8 + R(24)); if (i == 39) { u32 v = 0x01880000; patchp(A_TSS + 0x64, &v, 4); }
		pfx(o & 1 ? os : 0, 0); b(oo[o]); if (o >= 4) b(rnd()); go();
	}
	/* no coprocessor */
	for (int cr = 0; cr < 8; cr++) for (int k = 0; k < 4; k++) {
		static const int fe[4] = { E_REAL, E_P32, E_U32, E_V86 };
		u32 c0 = (cr & 1 ? 2 : 0) | (cr & 2 ? 4 : 0) | (cr & 4 ? 8 : 0);
		nv(fe[k], "WAIT"); V.st.f[F_CR0] |= c0; b(0x9b); go();
		for (int op = 0xd8; op < 0xe0; op++) for (int i = 0; i < 24; i++) { nv(fe[k], nm("ESC %02X", op)); V.st.f[F_CR0] |= c0; int as = R(2) ? 16 : 32, sg; if (i & 1) { b(op); b(0xc0 | rnd()); } else { pfx(0, as); b(op); modrm(mrand(as), R(8), tg(as), &sg, 1 << SP); } go(); }
	}
#undef B2
}
/* ================================================================ V86 */
static void g_v86(void)
{
	for (int pg = 0; pg < 2; pg++) for (int iopl = 0; iopl < 4; iopl++) for (int os = 16; os <= 32; os += 16) for (int rep = 0; rep < 25; rep++) {
		int e = pg ? E_PGV : E_V86;
		static const struct { const char *n; uint8_t c[4]; int l; } vi[] = { { "CLI", { 0xfa }, 1 }, { "STI", { 0xfb }, 1 }, { "PUSHF", { 0x9c }, 1 }, { "POPF", { 0x9d }, 1 }, { "INT Ib", { 0xcd, 0x40 }, 2 }, { "INT3", { 0xcc }, 1 },
			{ "INTO", { 0xce }, 1 }, { "IRET", { 0xcf }, 1 }, { "HLT", { 0xf4 }, 1 }, { "CLTS", { 0x0f, 0x06 }, 2 }, { "MOV CR0,Rd", { 0x0f, 0x22, 0xc0 }, 3 }, { "MOV Rd,CR0", { 0x0f, 0x20, 0xc0 }, 3 }, { "ARPL Ew,Gw", { 0x63, 0xc3 }, 2 },
			{ "LAR Gv,Ew", { 0x0f, 0x02, 0xc3 }, 3 }, { "LSL Gv,Ew", { 0x0f, 0x03, 0xc3 }, 3 }, { "VERR Ew", { 0x0f, 0x00, 0xe0 }, 3 }, { "SLDT Ew", { 0x0f, 0x00, 0xc0 }, 3 }, { "STR Ew", { 0x0f, 0x00, 0xc8 }, 3 }, { "LLDT Ew", { 0x0f, 0x00, 0xd0 }, 3 },
			{ "LTR Ew", { 0x0f, 0x00, 0xd8 }, 3 }, { "LMSW Ew", { 0x0f, 0x01, 0xf0 }, 3 }, { "SMSW Ew", { 0x0f, 0x01, 0xe0 }, 3 }, { "PUSH CS", { 0x0e }, 1 }, { "RETF", { 0xcb }, 1 }, { "#UD", { 0x0f, 0x0b }, 2 }, { "LGDT Ms", { 0x0f, 0x01, 0x17 }, 3 }, { "SGDT Ms", { 0x0f, 0x01, 0x07 }, 3 } };
		for (int i = 0; i < N(vi); i++) { nv(e, vi[i].n); fl(iopl << 12 | (R(2) ? IF : 0), 0x3000 | IF); u32 f[3] = { R(3) ? 0x200 : rnd(), 0x500 + R(0xb00), rnd() }; if (vi[i].c[0] == 0x9d) f[0] = rnd(); if (rep & 1) for (int j = 0; j < 3; j += 2) if (j || vi[i].c[0] == 0x9d) f[j] &= ~TF; frame(os, f, 3); pfx(os, 0); for (int j = 0; j < vi[i].l; j++) b(vi[i].c[j]); if (rep & 1) V.steps = 2; else V.opt |= O_PROBE; go(); }
		nv(e, "external interrupt"); fl(iopl << 12 | (rep & 2 ? IF : 0), 0x3000 | IF); V.opt |= O_IRQ; b(0x90); V.steps = 1 + (rep & 1); go();
	}
}
/* ================================================================ interrupts, instruction counting, the one-instruction shadows */
static void g_irq(void)
{
	static const struct { const char *n; uint8_t c[3]; int l; } it[] = { { "NOP", { 0x90 }, 1 }, { "STI", { 0xfb }, 1 }, { "CLI", { 0xfa }, 1 }, { "MOV SS", { 0x8e, 0xd3 }, 2 }, { "POP SS", { 0x17 }, 1 }, { "MOV DS", { 0x8e, 0xdb }, 2 }, { "HLT", { 0xf4 }, 1 }, { "POPF", { 0x9d }, 1 }, { "INC", { 0x42 }, 1 },
		{ "INT", { 0xcd, 0x41 }, 2 }, { "UD", { 0x0f, 0x0b }, 2 }, { "CMP", { 0x39, 0xc0 }, 2 }, { "JZ", { 0x74, 0 }, 2 } };
	for (int e = 0; e < 4; e++) for (int a = 0; a < N(it); a++) for (int c = 0; c < N(it); c++) for (int g = 0; g < N(it); g++) for (int n = 1; n <= 4; n++) for (int f = 0; f < 4; f++) {
		static const int ie[4] = { E_REAL, E_P32, E_U32, E_V86 };
		if (e && R(3)) continue;
		if (n > 2 && R(2)) continue;
		nv(ie[e], nm("slice: %s,%s,%s", it[a].n, it[c].n, it[g].n));
		const int q[3] = { a, c, g }; for (int i = 0; i < 3; i++) for (int j = 0; j < it[q[i]].l; j++) b(it[q[i]].c[j]);
		V.st.f[BX] = V.st.f[F_SEG + SS]; fl(f & 1 ? IF : 0, IF); if (f & 2) V.opt |= O_IRQ;
		u32 fr[4]; int nf = 0;	/* what POP SS and POPF find, in their order */
		for (int i = 0; i < 3; i++) if (q[i] == 4) fr[nf++] = V.st.f[F_SEG + SS]; else if (q[i] == 7) fr[nf++] = (R(3) ? IF : 0) | 2 | (rnd() & ARITH) | (V.st.f[F_FL] & 0x3000);
		if (nf) frame(V.e->c16 ? 16 : 32, fr, nf);
		if (R(4)) V.opt |= O_SLICE; V.steps = n; go();
	}
	for (int e = 0; e < 4; e++) for (int a = 0; a < N(it); a++) for (int n = 1; n < 4; n++) for (int f = 0; f < 4; f++) {	/* with TF: a 386 traps after each */
		static const int ie[4] = { E_REAL, E_P32, E_U32, E_V86 };
		nv(ie[e], nm("TF set: %s", it[a].n)); fl(TF | (f & 1 ? IF : 0), TF | IF); V.st.f[BX] = V.st.f[F_SEG + SS]; u32 v = a == 4 ? V.st.f[F_SEG + SS] : 0x202 | (f & 2 ? TF : 0); frame(V.e->c16 ? 16 : 32, &v, 1);
		for (int j = 0; j < it[a].l; j++) b(it[a].c[j]); V.steps = n; go();
	}
	for (int e = 0; e < 4; e++) for (int i = 0; i < 300; i++) {	/* waiting for an interrupt: IRET and POPF end the slice, REP does not */
		static const int ie[4] = { E_REAL, E_P32, E_P16, E_V86 }; int o = i % 3;
		nv(ie[e], o == 0 ? "IRET, interrupt waiting" : o == 1 ? "POPF, interrupt waiting" : "HLT, interrupt waiting"); fl(0, IF); V.opt |= O_IRQ | O_SLICE; V.steps = 1 + R(4);
		u32 f[3] = { 0x200, V.st.f[F_SEG + CS], R(2) ? 0x202 : 2 }; if (ie[e] == E_V86) f[2] |= 0x3000; if (o == 1) f[0] = f[2]; frame(V.e->c16 ? 16 : 32, f, 3); b(o == 0 ? 0xcf : o == 1 ? 0x9d : 0xf4); go();
	}
}
/* ================================================================ paging */
static void g_page(void)
{
	/* instructions that touch [t] (32-bit code, flat, EDI = t; ESP = t for the stack ones), n bytes at t + at */
	static const struct { const char *n; uint8_t c[5]; int l, stk, at, len; } pi[] = {
		{ "MOV Gb,Eb", { 0x8a, 0x07 }, 2, 0, 0, 1 }, { "MOV Eb,Gb", { 0x88, 0x07 }, 2, 0, 0, 1 }, { "MOV Gv,Ev", { 0x8b, 0x07 }, 2, 0, 0, 4 }, { "MOV Ev,Gv", { 0x89, 0x07 }, 2, 0, 0, 4 }, { "MOV Gw,Ew", { 0x66, 0x8b, 0x07 }, 3, 0, 0, 2 }, { "MOV Ew,Gw", { 0x66, 0x89, 0x07 }, 3, 0, 0, 2 },
		{ "ADD Ev,Gv", { 0x01, 0x07 }, 2, 0, 0, 4 }, { "ADD Gv,Ev", { 0x03, 0x07 }, 2, 0, 0, 4 }, { "CMP Ev,Gv", { 0x39, 0x07 }, 2, 0, 0, 4 }, { "INC Eb", { 0xfe, 0x07 }, 2, 0, 0, 1 }, { "NEG Ev", { 0xf7, 0x1f }, 2, 0, 0, 4 }, { "XCHG Ev,Gv", { 0x87, 0x07 }, 2, 0, 0, 4 }, { "SHL Ev,0", { 0xc1, 0x27, 0 }, 3, 0, 0, 4 },
		{ "SHLD Ev,Gv,Ib", { 0x0f, 0xa4, 0x07, 4 }, 4, 0, 0, 4 }, { "BT Ev,Ib", { 0x0f, 0xba, 0x27, 3 }, 4, 0, 0, 4 }, { "BTS Ev,Ib", { 0x0f, 0xba, 0x2f, 3 }, 4, 0, 0, 4 }, { "SETZ Eb", { 0x0f, 0x94, 0x07 }, 3, 0, 0, 1 }, { "MOVZX Gv,Ew", { 0x0f, 0xb7, 0x07 }, 3, 0, 0, 2 },
		{ "ARPL Ew,Gw", { 0x63, 0x07 }, 2, 0, 0, 2 }, { "BOUND Gv,Ma", { 0x62, 0x07 }, 2, 0, 0, 8 }, { "LES Gv,Mp", { 0xc4, 0x07 }, 2, 0, 0, 6 }, { "SIDT Ms", { 0x0f, 0x01, 0x0f }, 3, 0, 0, 6 }, { "LGDT Ms", { 0x0f, 0x01, 0x17 }, 3, 0, 0, 6 }, { "MOV Ew,Sw", { 0x8c, 0x1f }, 2, 0, 0, 2 },
		{ "PUSH Ev", { 0xff, 0x37 }, 2, 0, 0, 4 }, { "POP Ev", { 0x8f, 0x07 }, 2, 0, 0, 4 }, { "CALL Ev", { 0xff, 0x17 }, 2, 0, 0, 4 }, { "STOSB", { 0xaa }, 1, 0, 0, 1 }, { "STOSD", { 0xab }, 1, 0, 0, 4 }, { "SCASD", { 0xaf }, 1, 0, 0, 4 }, { "REP STOSD", { 0xf3, 0xab }, 2, 0, 0, 20 },
		{ "REPE SCASB", { 0xf3, 0xae }, 2, 0, 0, 5 }, { "REP MOVSB", { 0xf3, 0xa4 }, 2, 0, 0, 5 }, { "REP MOVSD", { 0xf3, 0xa5 }, 2, 0, 0, 20 }, { "MOVSD", { 0xa5 }, 1, 0, 0, 4 }, { "CMPSD", { 0xa7 }, 1, 0, 0, 4 }, { "REP INSD", { 0xf3, 0x6d }, 2, 0, 0, 20 }, { "INSB", { 0x6c }, 1, 0, 0, 1 },
		{ "PUSH reg", { 0x53 }, 1, 1, -4, 4 }, { "PUSH reg16", { 0x66, 0x53 }, 2, 1, -2, 2 }, { "POP reg", { 0x5b }, 1, 1, 0, 4 }, { "PUSHA", { 0x60 }, 1, 1, -32, 32 }, { "POPA", { 0x61 }, 1, 1, 0, 32 }, { "PUSHF", { 0x9c }, 1, 1, -4, 4 }, { "POPF", { 0x9d }, 1, 1, 0, 4 }, { "CALL Jv", { 0xe8, 0, 0, 0, 0 }, 5, 1, -4, 4 },
		{ "RET", { 0xc3 }, 1, 1, 0, 4 }, { "ENTER 8,0", { 0xc8, 8, 0, 0 }, 4, 1, -4, 4 }, { "ENTER 8,2", { 0xc8, 8, 0, 2 }, 4, 1, -12, 12 }, { "PUSH DS", { 0x1e }, 1, 1, -4, 2 }, { "POP ES", { 0x07 }, 1, 1, 0, 2 }, { "RETF", { 0xcb }, 1, 1, 0, 8 }, { "IRET", { 0xcf }, 1, 1, 0, 12 }, { "LEAVE", { 0xc9 }, 1, 2, 0, 4 } };
	static const uint32_t pl[3] = { 0x60000, 0x400000, 0x74000 };
	for (int i = 0; i < N(pi); i++) for (int u = 0; u < 2; u++) for (int wp = 0; wp < 2; wp++) for (int f1 = 0; f1 < 32; f1++) for (int c = 0; c < 4; c++) {
		/* c 0: inside one page; 1..3: across, with the second page's rights running */
		int len = pi[i].len, f2 = c ? (int)R(8) : 7;
		if (c && len == 1) continue;
		if (wp && f1 >= 8 && R(2)) continue;
		nv(u ? E_PGU : E_PG, pi[i].n); if (wp) V.st.f[F_CR0] |= 0x10000;
		int big = c == 0 && R(4) == 0;	/* through the second page directory entry */
		u32 page = pl[big] + (R(8) << 12), at = c ? 0x1000 - 1 - R(len - 1) : 0x40 + R(0xf00), t = page + at - pi[i].at;
		int A = (f1 & 7) | (f1 & 8 ? 0x20 : 0) | (f1 & 16 ? 0x40 : 0);
		if (big) { u32 v = A_PT1 | (A & 0x27); patchp(A_PD + 4, &v, 4); }
		else { pte(page >> 12, A); if (c) pte((page >> 12) + 1, f2 | (R(2) ? 0x20 : 0)); }
		V.st.f[DI] = t; V.st.f[CX] = pi[i].n[0] == 'R' ? 5 : V.st.f[CX]; V.st.f[SI] = 0x52000 + R(0x1000); V.st.f[DX] = (V.st.f[DX] & 0xffff0000) | R(0x7f0);
		if (pi[i].stk == 1) V.st.f[SP] = t; if (pi[i].stk == 2) V.st.f[BP] = t; if (!strcmp(pi[i].n, "ENTER 8,2")) V.st.f[BP] = 0x52100;
		int us = u ? R3 + 3 : 0;
		if (!strcmp(pi[i].n, "RETF") || !strcmp(pi[i].n, "IRET")) { patch32(t, 0x4c200); patch32(t + 4, S_FC + us); patch32(t + 8, 0x202); }
		if (!strcmp(pi[i].n, "LES Gv,Mp")) patch32(t + 4, S_FD + us); if (!strcmp(pi[i].n, "POP ES")) patch32(t, S_FD + us);
		if (!strcmp(pi[i].n, "REP MOVSB") && R(3) == 0) { V.st.f[SI] = t; V.st.f[DI] = 0x52100; }	/* the source faults */
		for (int j = 0; j < pi[i].l; j++) b(pi[i].c[j]);
		go();
	}
	/* instruction fetch: a page that is not there, or not for this ring; an instruction across two pages */
	static const struct { const char *n; uint8_t c[12]; int l; } fi[] = { { "fetch NOP", { 0x90 }, 1 }, { "fetch MOV reg,Iv", { 0xb8, 1, 2, 3, 4 }, 5 }, { "fetch 66 MOV Ew,Iw", { 0x66, 0xc7, 0x05, 0, 0x20, 5, 0, 9, 9 }, 9 }, { "fetch JMP Jv", { 0xe9, 0, 1, 0, 0 }, 5 },
		{ "fetch ADD Ev,Iv", { 0x81, 0x84, 0x24, 0x40, 0, 0, 0, 0x11, 0x22, 0x33, 0x44 }, 11 }, { "fetch JZ Jv", { 0x0f, 0x84, 0, 1, 0, 0 }, 6 }, { "fetch PUSH Ib", { 0x6a, 0x81 }, 2 }, { "fetch CALL Ap", { 0x9a, 0, 2, 4, 0, S_FC, 0 }, 7 } };
	for (int i = 0; i < N(fi); i++) for (int u = 0; u < 2; u++) for (int f1 = 0; f1 < 8; f1++) for (int f2 = 0; f2 < 8; f2++) for (int k = 0; k <= fi[i].l; k++) {
		nv(u ? E_PGU : E_PG, fi[i].n); V.st.f[F_IP] = 0x62000 - k; pte(0x61, f1 | (R(2) ? 0x20 : 0)); pte(0x62, f2); for (int j = 0; j < fi[i].l; j++) b(fi[i].c[j]); if (R(4) == 0) V.steps = 2; go();
	}
	/* the descriptor itself lies on a page with these rights: LDT at linear 43c00, page 43 */
	for (int u = 0; u < 2; u++) for (int f = 0; f < 8; f++) for (int o = 0; o < 11; o++) for (int i = 0; i < 6; i++) {
		static const char *const dn[11] = { "MOV DS,Ew (LDT page)", "MOV ES,Ew (LDT page)", "MOV SS,Ew (LDT page)", "LAR (LDT page)", "LSL (LDT page)", "VERR (LDT page)", "VERW (LDT page)", "JMP Ap (LDT page)", "CALL Ap (LDT page)", "POP FS (LDT page)", "LLDT, LDT page" };
		nv(u ? E_PGU : E_PG, dn[o]); gdt(S_LDT, mkdesc(0x40000 + A_LDT, 0xff, 0x82)); pte(0x43, f);
		int us = u ? R3 + 3 : 0, ds = (S_FD | 4) + us, cs = (S_FC | 4) + us; V.st.f[SI] = (rnd() << 16) | ds;
		switch (o) {
		case 0: b(0x8e); b(0xde); break; case 1: b(0x8e); b(0xc6); break; case 2: b(0x8e); b(0xd6); break;
		case 3: case 4: b(0x0f); b(o - 1); b(0xd6); break; case 5: b(0x0f); b(0); b(0xe6); break; case 6: b(0x0f); b(0); b(0xee); break;
		case 7: case 8: b(o == 7 ? 0xea : 0x9a); d(0x4c200); w(cs); break;
		case 9: patchsz(V.st.f[SP], ds, 4); b(0x0f); b(0xa1); break;
		case 10: V.st.f[SI] = S_LDT; b(0x0f); b(0); b(0xd6); b(0x8e); b(0xdf); V.st.f[DI] = ds; V.steps = 2; break; }
		go();
	}
	/* a fault, then the entry is repaired by the "handler" and the instruction restarted: sequences */
	for (int u = 0; u < 2; u++) for (int i = 0; i < 300; i++) {	/* TLB: use, change the entry, flush by CR3, use */
		if (u) continue;
		nv(E_PG, "PTE changed, CR3 reloaded"); u32 pg = 0x60 + R(8); V.st.f[DI] = pg << 12 | R(0xff0); V.st.f[BX] = A_PT0 + pg * 4; V.st.f[AX] = (0x10 + R(16)) << 12 | (R(4) ? 7 : R(8)); V.st.f[CX] = A_PD;
		b(0x8b); b(0x17); b(0x89); b(0x03); b(0x0f); b(0x22); b(0xd9); b(0x8b); b(0x37); b(0x89); b(0x37); V.steps = 1 + i % 5; if (R(2)) V.opt |= O_SLICE; go();
		nv(E_PG, "WP switched"); pg = 0x60 + R(8); pte(pg, 5); V.st.f[DI] = pg << 12 | R(0xff0); V.st.f[AX] = 0x80010001; b(0x89); b(0x17); b(0x0f); b(0x22); b(0xc0); b(0x89); b(0x17); V.steps = 1 + i % 3; if (R(2)) V.opt |= O_SLICE; go();
	}
}
/* ================================================================ the whole opcode map, with noise around it */
static int post486(int op) { return op == 0x08 || op == 0x09 || (op >= 0x0c && op <= 0x1f) || (op >= 0x27 && op < 0x80) || op == 0xa2 || op == 0xa6 || op == 0xa7 || op == 0xaa || op == 0xae || op == 0xb0 || op == 0xb1 || op == 0xb8 || op == 0xb9 || op >= 0xc0; }
static void map1(int e, int esc, int op, int pf, int post)
{
	static const uint8_t px[12][2] = { { 0, 0 }, { 0x66, 0 }, { 0x67, 0 }, { 0x66, 0x67 }, { 0xf3, 0 }, { 0xf2, 0 }, { 0xf0, 0 }, { 0x2e, 0 }, { 0x64, 0x66 }, { 0x36, 0x67 }, { 0xf3, 0x66 }, { 0x26, 0x3e } };
	nv(e, nm(esc ? "0F %02X" : "%02X", op));
	V.undef = 0;
	if (px[pf][0]) b(px[pf][0]); if (px[pf][1]) b(px[pf][1]);
	if (esc) b(0x0f); b(op); int m = rnd() & 255; b(m); for (int i = 0; i < 9; i++) b(R(3) ? rnd() : R(4));
	int str = !esc && ((op >= 0xa4 && op <= 0xaf) || (op >= 0x6c && op <= 0x6f));
	for (int i = 0; i < 8; i++) if (i != SP && R(2)) V.st.f[i] = tg(16);
	int prefix = !esc && ((op & 0xe7) == 0x26 || (op >= 0x64 && op <= 0x67) || op == 0xf0 || op == 0xf2 || op == 0xf3);
	if (str || prefix || pf == 4 || pf == 5 || pf == 10) V.st.f[CX] = R(12);
	fl(R(2) ? DF : 0, DF);
	V.undef = ARITH;	/* not worked out here: g_alu .. g_bit have the exact masks */
	int q = 0; while (q < V.n && ((V.code[q] & 0xe7) == 0x26 || (V.code[q] >= 0x64 && V.code[q] <= 0x67) || V.code[q] == 0xf0 || V.code[q] == 0xf2 || V.code[q] == 0xf3)) q++;
	if (V.code[q] == 0xfb) return;		/* STI takes the next (noise) instruction along: g_irq has that */
	if (post || (V.code[q] == 0x0f && post486(V.code[q + 1]))) { if (V.code[q + 1] == 0x31) return; V.opt |= O_POST486; }
	go();
}
static void g_map(void)
{
	for (int e = 0; e < NENV; e++) for (int op = 0; op < 256; op++) for (int pf = 0; pf < 12; pf++) {
		if (op == 0x0f) continue;
		int n = 6; if (op >= 0xf6 || (op & 0xfc) == 0x80 || (op & 0xf4) == 0xd0) n = 20;
		for (int i = 0; i < n; i++) map1(e, 0, op, pf, 0);
	}
	for (int e = 0; e < NENV; e++) for (int op = 0; op < 256; op++) if (!post486(op)) for (int pf = 0; pf < 12; pf++) for (int i = 0; i < (op < 2 || op == 0xba ? 24 : 4); i++) map1(e, 1, op, pf, 0);
}
static void g_486(void)
{
	for (int e = 0; e < 6; e++) for (int op = 0; op < 256; op++) if (post486(op) && op != 0x31) for (int i = 0; i < 24; i++) map1(e, 1, op, R(4), 1);
	for (int sz = 8; sz <= 32; sz *= 2) { int n; const u32 *v = vals(sz, &n); for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) for (int o = 0; o < 2; o++) for (int eq = 0; eq < 2; eq++) {
		nv(R(2) ? E_P32 : E_REAL, o ? (sz == 8 ? "XADD Eb,Gb" : "XADD Ev,Gv") : sz == 8 ? "CMPXCHG Eb,Gb" : "CMPXCHG Ev,Gv"); V.opt |= O_POST486; setr(sz, CX, v[i]); setr(sz, DX, v[j]); if (eq) setr(sz, AX, v[i]);
		pfx(sz == 8 ? 0 : sz, 0); b(0x0f); b((o ? 0xc0 : 0xb0) | (sz != 8)); b(0xd1); native(); go(); } }
	for (int r = 0; r < 8; r++) for (int i = 0; i < 20; i++) { nv(E_P32, "BSWAP"); V.opt |= O_POST486; b(0x0f); b(0xc8 | r); if (r != SP) native(); go(); }
}

static const struct { const char *n; void (*f)(void); } groups[] = { { "alu", g_alu }, { "shift", g_shift }, { "muldiv", g_muldiv }, { "bcd", g_bcd }, { "misc", g_misc }, { "bit", g_bit }, { "addr", g_addr },
	{ "stack", g_stack }, { "string", g_string }, { "pairs", g_pairs }, { "seg", g_seg }, { "far", g_far }, { "int", g_int }, { "sys", g_sys }, { "v86", g_v86 }, { "irq", g_irq }, { "page", g_page }, { "map", g_map }, { "i486", g_486 } };
int main(int argc, char **argv)
{
	if (argc < 3) { for (int i = 0; i < N(groups); i++) printf("%s%s", groups[i].n, i + 1 < N(groups) ? " " : "\n"); return 1; }
	init_gen();
	const char *log = getenv("GENLOG"); if (!log) log = "/dev/null";
	int fd2 = dup(2); err = fdopen(fd2, "w"); setvbuf(err, 0, _IONBF, 0); freopen(log, "w", stderr);
	rs = 0x9e3779b97f4a7c15ull * (argc > 3 ? strtoull(argv[3], 0, 0) * 2 + 1 : 1);
	for (const char *p = argv[1]; *p; p++) rs = (rs ^ *p) * 0x100000001b3ull;
	fo = fopen(argv[2], "wb+");
	static char obuf[1 << 20]; setvbuf(fo, obuf, _IOFBF, sizeof obuf);
	/* the names are known at the end only: the vectors go to the front with room for the header, the names after them */
	FileHdr h; memset(&h, 0, sizeof h); memcpy(h.magic, MAGIC, 8); h.nenv = NENV; h.imgsize = RAM + SLACK;
	fwrite(&h, sizeof h, 1, fo); fwrite(img, 1, RAM + SLACK, fo);
	for (int i = 0; i < NENV; i++) { EnvRec r; memset(&r, 0, sizeof r); strncpy(r.name, ename[i], 11); r.st = env[i].st; r.c16 = env[i].c16; fwrite(&r, sizeof r, 1, fo); }
	int ok = 0;
	for (int i = 0; i < N(groups); i++) if (!strcmp(argv[1], groups[i].n)) { groups[i].f(); ok = 1; }
	if (!ok) { fprintf(err, "no group %s\n", argv[1]); return 1; }
	fwrite(names, NAMELEN, nnames, fo);
	h.nvec = nvec; h.nname = nnames;
	fseek(fo, 0, SEEK_SET); fwrite(&h, sizeof h, 1, fo);
	long len; fseek(fo, 0, SEEK_END); len = ftell(fo); fclose(fo);
	fprintf(err, "%-7s %8ld vectors, %5d names, %5.1f MB; dropped: %ld reference gave up, %ld hung, %ld start state not loadable, %ld too long\n", argv[1], nvec, nnames, len / 1e6, nskip_abort, nskip_hang, nskip_setup, nskip_long);
	return 0;
}
