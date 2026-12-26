/* fputest.c: the vectors of fpugen.h on our core, against the answers of a real x87 (realfpu.c).
 * fputest <answers> [-g group] [-k examples of each kind] [-op hex] [-v]    Exit code 1: a difference that is not of an accepted class. */
#ifdef BARE			/* as Cortex-M33 code: m33.sh */
#include "bare.h"
#endif
#include "fpugen.h"
#include "vnb386_ext.h"
#define IMG 0x10000
#define MEM 0x11000
#define OUT 0x12000
#define COD 0x20000
#define AXO 0x13000
static u8 ram[1 << 20];
static const char *mn(const Vec *v)
{
	static char b[40];
	static const char *a[] = { "FADD", "FMUL", "FCOM", "FCOMP", "FSUB", "FSUBR", "FDIV", "FDIVR" };
	static const char *e[] = { "FCHS", "FABS", "?", "?", "FTST", "FXAM", "?", "?", "FLD1", "FLDL2T", "FLDL2E", "FLDPI", "FLDLG2", "FLDLN2", "FLDZ", "?",
		"F2XM1", "FYL2X", "FPTAN", "FPATAN", "FXTRACT", "FPREM1", "FDECSTP", "FINCSTP", "FPREM", "FYL2XP1", "FSQRT", "FSINCOS", "FRNDINT", "FSCALE", "FSIN", "FCOS" };
	static const char *mm[4][8] = { { "FLD m32", "?", "FST m32", "FSTP m32", "FLDENV", "FLDCW", "FNSTENV", "FNSTCW" }, { "FILD m32", "?", "FIST m32", "FISTP m32", "?", "FLD m80", "?", "FSTP m80" },
		{ "FLD m64", "?", "FST m64", "FSTP m64", "FRSTOR", "?", "FNSAVE", "FNSTSW" }, { "FILD m16", "?", "FIST m16", "FISTP m16", "FBLD", "FILD m64", "FBSTP", "FISTP m64" } };
	static const char *mt[] = { "m32", "m32i", "m64", "m16i" };
	u32 op = v->op >> 8, m = v->op & 255, g = m >> 3 & 7;
	if (v->op == 0x9b) return "WAIT";
	if (m < 0xc0) { if (op & 1) return mm[op >> 1][g]; sprintf(b, "%s %s", a[g], mt[op >> 1]); return b; }
	if (op == 1 && m >= 0xe0) return e[m - 0xe0];
	if (!(op & 1)) { sprintf(b, op == 2 ? "FUCOMPP" : "%s %s", a[g], op == 0 ? "ST,STi" : op == 4 ? "STi,ST" : "P"); return b; }
	sprintf(b, "D%X /%u", 8 + op, g);
	return b;
}
typedef struct { char name[24]; long n, bad, ulp1, far, acc[8]; double worst; int shown; } Stat;
static Stat st[NG * 64]; static int nst;
static Stat *stat_of(u32 g, const char *n) { char b[24]; snprintf(b, sizeof b, "%s", n); for (int i = 0; i < nst; i++) if (!strcmp(st[i].name, b)) return &st[i]; strcpy(st[nst].name, b); return &st[nst++]; }
static u16 W(const uint16_t *w, int i) { return w[i]; }
static void show(const char *t, const uint16_t *w)
{
	printf("     %s cw %04x sw %04x tw %04x ip %04x dp %04x |", t, w[0], w[2], w[4], w[6], w[10]);
	for (int i = 0; i < 8; i++) { const uint16_t *r = w + 14 + 5 * i; printf(" %04x:%04x%04x%04x%04x", r[4], r[3], r[2], r[1], r[0]); }
	printf(" | mem %04x%04x%04x%04x%04x ax %04x%s\n", w[58], w[57], w[56], w[55], w[54], w[118], w[119] ? " FAULT" : "");
}
#include "accept.h"
int main(int argc, char **argv)
{
	int only = -1, ex = 2; FILE *dump = NULL; u32 opf = 0;
	for (int i = 2; i < argc; i++) { if (!strcmp(argv[i], "-g")) only = atoi(argv[++i]); else if (!strcmp(argv[i], "-k")) ex = atoi(argv[++i]); 
#ifndef BARE
		else if (!strcmp(argv[i], "-dump")) dump = fopen(argv[++i], "wb");
#endif
		 else if (!strcmp(argv[i], "-op")) opf = strtoul(argv[++i], 0, 16); }
#ifdef BARE
	u8 *d = map_file(argv[1]), *p = d + 16;
#else
	FILE *f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
	u8 *d = malloc(sz), *p = d + 16; if (fread(d, 1, sz, f) != (size_t)sz) return 2;
#endif
	u32 *h = (u32 *)d; long tot = 0, totbad = 0;
	CPU_CB *cb; CPUI386 *cpu = cpui386_new(3, (char *)ram, sizeof ram, &cb);
	cpui386_enable_fpu(cpu);
	for (int i = 0; i < 32; i++) { u32 e[2] = { 8 << 16 | (COD + 0x200) & 0xffff, COD & 0xffff0000 | 0x8e00 }; memcpy(ram + 0x30000 + 8 * i, e, 8); }
	{ u32 e[2] = { 0xffff, 0xcf9b00 }; memcpy(ram + 0x31008, e, 8); }
	ram[COD + 0x200] = 0xf4;
	if (h[0] != 0x46505531 || h[3] != NG) { printf("wrong file\n"); return 2; }
	for (u32 g = 0; g < NG; g++) {
		nst = 0; memset(st, 0, sizeof st);
		for (u32 i = 0; i < h[1]; i++) {
			Vec v; uint16_t want[NW], got[NW], a0[NW]; u8 *mask;
			memset(&v, 0, sizeof v); memset(v.mem, 0x5a, 128);
			memcpy(&v.len, p, 12); memcpy(&v.op, p + 12, 2); p += 14; memcpy(v.code, p, v.len); p += v.len;
			memcpy(v.img, p, 108); p += 108; memcpy(v.mem, p, MEMLEN(g)); p += MEMLEN(g);
			mask = p; p += 15;
			start_words(&v, want); memcpy(a0, want, sizeof a0);
			for (int j = 0; j < NW; j++) if (mask[j >> 3] >> (j & 7) & 1) { memcpy(&want[j], p, 2); p += 2; }
			if (only >= 0 && (u32)only != g) continue;
			if (opf && v.op != opf) continue;
			for (int j = 0; j < v.nfix; j++) { u32 x = MEM; memcpy(v.code + v.fix[j], &x, 4); }
			u8 *q = ram + COD; u32 x;
			memcpy(ram + IMG, v.img, 108); memcpy(ram + MEM, v.mem, 128); memset(ram + OUT, 0, 108);
			*q++ = 0xdd; *q++ = 0x25; x = IMG; memcpy(q, &x, 4); q += 4; u32 ip0 = q - ram;
			memcpy(q, v.code, v.len); q += v.len; *q++ = 0x89; *q++ = 5; x = AXO; memcpy(q, &x, 4); q += 4;
			*q++ = 0xdd; *q++ = 0x35; x = OUT; memcpy(q, &x, 4); q += 4;
			CPUI386_State s; memset(&s, 0, sizeof s);
			s.cr0 = 1; s.ip = COD; s.flags = 2; s.gpr[4] = 0x40000; s.idt_base = 0x30000; s.idt_limit = 255; s.gdt_base = 0x31000; s.gdt_limit = 15; for (int j = 0; j < 8; j++) s.seg[j] = 8;
			cpui386_set_state(cpu, &s); cpu_setexc(cpu, 0, 0);
			cpui386_step(cpu, 1 + v.nins);
			int fault = cpui386_get_excno(cpu);
			if (!fault) { cpui386_step(cpu, 2); fault = cpui386_get_excno(cpu); }
			else cpui386_reset(cpu);
			if (fault) memcpy(got, a0, sizeof got); else { memcpy(got, ram + OUT, 108); memcpy(got + 54, ram + MEM, 128); }
			memcpy(got + 118, ram + AXO, 2); if (fault) got[118] = 0; got[119] = fault == 16 ? 1 : fault;
			u32 ip, dp; memcpy(&ip, got + 6, 4); memcpy(&dp, got + 10, 4);
			if (!fault) { if (ip) ip = ip - ip0 + 0x100; if (dp) dp = dp - MEM + 0x200; } memcpy(got + 6, &ip, 4); memcpy(got + 10, &dp, 4);
			got[8] = want[8]; got[9] = want[9]; if (!want[10] && !want[11]) got[10] = got[11] = 0; got[12] = want[12];		/* selectors and opcode: a modern CPU does not keep them */
			Stat *t = stat_of(g, mn(&v)); t->n++; tot++;
			if (dump) { fwrite(&v.op, 2, 1, dump); fwrite(a0, 2, 54, dump); fwrite(want, 2, 54, dump); fwrite(got, 2, 54, dump); }
			if (!memcmp(got, want, sizeof got)) continue;
			int c = accept_diff(&v, a0, want, got, t);
			if (c > 0) { t->acc[c - 1]++; continue; }
			t->bad++; totbad++;
			if (t->shown++ < ex) {
				printf("  %s, group %s #%u:", mn(&v), gname[g], i); for (int j = 0; j < v.len; j++) printf(" %02x", v.code[j]); printf("\n");
				show("in  ", a0); show("real", want); show("ours", got);
			}
		}
		if (only >= 0 && (u32)only != g) continue;
		printf("== %s\n", gname[g]);
		for (int i = 0; i < nst; i++) {
			printf("   %-14s %7ld vectors, %ld different", st[i].name, st[i].n, st[i].bad);
			for (int c = 0; c < NACC; c++) if (st[i].acc[c]) printf("; %s %ld", accn[c], st[i].acc[c]);
			if (st[i].worst > 0) printf("; furthest %.0f units of the last place", st[i].worst);
			printf("\n");
		}
	}
	printf("ALL %ld vectors, %ld different\n", tot, totbad);
	return totbad != 0;
}
