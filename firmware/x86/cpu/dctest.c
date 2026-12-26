/* dctest.c: does a segment load, far transfer or jump ever use something out of date? Random programs that rewrite descriptors,
 * switch GDTR and LDTR, change page tables (always followed by INVLPG or a CR3 load), turn paging on and off, and in between load
 * segments, read through them, call, return, interrupt, jump far and near and copy strings. Prints a hash of the state after
 * every slice; build it once with each core and compare the two outputs: dctest <programs> [seed] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "i386.h"
#define MEM 0x200000
static u8 mem[MEM + 64], *pc;
static uint64_t rs;
static u32 R(u32 n) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (u32)(rs >> 16) % n; }
static void b(int n, ...) { __builtin_va_list a; __builtin_va_start(a, n); while (n--) *pc++ = __builtin_va_arg(a, int); __builtin_va_end(a); }
static void w(u32 v) { b(2, v & 255, v >> 8 & 255); }
static void d(u32 v) { w(v); w(v >> 16); }
static void w32(u32 a, u32 v) { memcpy(mem + a, &v, 4); }
static int irq(void *o) { (void)o; return 0x20; }
static u32 rdp(void *o, int p) { (void)o; (void)p; return 0; }
static void wrp(void *o, int p, u32 v) { (void)o; (void)p; (void)v; }
enum { GA = 0x1000, GB = 0x1800, LA = 0x2000, LB = 0x2800, IDT = 0x3000, PTRS = 0x3800, PD = 0x4000, PT = 0x5000, CODE = 0x20000, SUB = 0x30000 };
/* data selectors: 60..98 in the GDTs, 7.. in the LDTs; code selectors A0..B8 (GDT), 47..5F (LDT); both 400h apart as well */
static u32 dsel(void) { u32 s = R(2) ? 0x60 + 8 * R(8) : 7 + 8 * R(8); return s + (s & 4 ? 0x400 * R(2) : 0); }
static u32 csel(void) { return R(2) ? 0xa0 + 8 * R(4) : 0x44 + 8 * R(4); }
static u32 lin(u32 s, int alt) { return (s & 4 ? alt ? LB : LA : alt ? GB : GA) + (s & 0xfff8); }
static void desc(u32 at, u32 base, u32 lim, u32 acc, u32 fl) { w32(at, (lim & 0xffff) | base << 16); w32(at + 4, (base >> 16 & 255) | acc << 8 | (lim & 0xf0000) | fl << 20 | (base & 0xff000000)); }
static u32 subbase(void) { return SUB + 0x1000 * R(4) + 16 * R(2); }
static void put16(u32 a, u32 v) { b(2, 0xc7, 0x06); w(a); w(v); }		/* mov word [a],v; DS = flat 64K */
static void put32(u32 a, u32 v) { b(3, 0x66, 0xc7, 0x06); w(a); d(v); }
static void flush(u32 la) { if (R(2)) { b(3, 0x0f, 0x20, 0xd8); b(3, 0x0f, 0x22, 0xd8); } else { b(2, 0x66, 0xbb); d(la); b(5, 0x67, 0x0f, 0x01, 0x3b, 0x90); } }
static void insn(u32 start)
{
	u32 s, a, i, n;
	static const u8 acc[] = { 0x93, 0x92, 0x9b, 0x91, 0xb3, 0xf3, 0x97, 0x93, 0x92, 0x93, 0x13, 0x82 };
	switch (R(17)) {
	case 0: case 1: case 2:				/* load ES FS GS or SS-free DS copy and read through it */
		s = R(12) ? dsel() : R(4);
		b(1, 0xb8); w(s);
		i = R(3);
		if (R(3) == 0) { b(1, 0x50); if (i == 0) b(1, 0x07); else b(2, 0x0f, i == 1 ? 0xa1 : 0xa9); }
		else b(2, 0x8e, i == 0 ? 0xc0 : i == 1 ? 0xe0 : 0xe8);
		if (s > 3) { b(3, i == 0 ? 0x26 : i == 1 ? 0x64 : 0x65, 0x03, 0x2e); w(R(0x4000) & ~1); }	/* add bp,[..] */
		break;
	case 3: case 4:					/* a new data descriptor */
		s = dsel(); a = lin(s, R(2));
		if (R(2)) put16(a + 2, R(0x10000)); else put16(a + 4, R(16) | acc[R(sizeof acc - (R(6) ? 2 : 0))] << 8);
		break;
	case 5: case 6:					/* another code segment under the same selector */
		s = csel(); a = lin(s, R(2));
		n = subbase();
		put16(a + 2, n); 
		if (R(4) == 0) put16(a + 4, n >> 16 | (R(8) ? 0x9b : 0x9f) << 8);
		break;
	case 7: b(3, 0x0f, 0x01, 0x16); w(PTRS + 8 * R(2)); break;		/* LGDT */
	case 8: b(1, 0xb8); w(0x50 + 8 * R(2)); b(3, 0x0f, 0x00, 0xd0); break;	/* LLDT */
	case 9: case 10: b(1, 0x9a); w(0x100 * R(4)); w(csel()); break;		/* CALL far to a RETF */
	case 11: b(2, 0xcd, 0x30 + R(8)); break;
	case 12:					/* exchange the pages behind the tables, the subroutines or the data */
		n = R(3) == 0 ? 1 : R(2) ? 0x30 + R(4) : 0x40 + R(16);
		a = R(2) ? n : n == 1 ? 0x100 : 0x30 + R(4);
		if (n == 1 || a == 1) a = R(2) ? 1 : 0x100;
		put32(PT + 4 * n, a << 12 | 7);
		flush(n << 12);
		break;
	case 13:					/* paging on or off */
		b(3, 0x0f, 0x20, 0xc0); b(2, 0x66, R(2) ? 0x0d : 0x25); if (pc[-1] == 0x0d) d(0x80000000u); else d(0x7fffffff); b(3, 0x0f, 0x22, 0xc0);
		break;
	case 14:					/* a near jump across pages */
		a = pc - mem - start; n = (0x1000 + R(0x5000)) & ~15;
		if (a + 0x8000 + n < 0xff00) { u8 *t = mem + start + 0x8000 + n; if (t[0] != 0x90 || t[1] != 0x90 || t[4] != 0x90) break;
			b(1, 0xe9); w(0x8000 + n - a - 3); s = pc - mem - start; t[0] = 0x45; t[1] = 0xe9; n = s - (0x8000 + n + 4); t[2] = n; t[3] = n >> 8; t[4] = 0xcc; }
		break;
	case 15:					/* string copies, both directions, overlapping or not; ES = scratch */
		b(1, 0xb8); w(0x40); b(2, 0x8e, 0xc0); b(1, 0x1e); b(2, 0x8e, 0xd8);
		b(1, 0xbe); w(n = R(4) ? R(0x3000) : 0xfff0 + R(16)); b(1, 0xbf); w(R(2) ? n + R(40) - 20 : R(0x3000)); b(1, 0xb9); w(R(5) ? R(70) : R(3000));
		b(1, R(2) ? 0xfd : 0xfc); if (R(2)) b(1, 0x66); b(2, 0xf3, R(3) ? 0xa5 : 0xa4); b(2, 0xfc, 0x1f);
		break;
	default:
		if (R(2)) b(2, 0x60, 0x61); else if (R(2)) b(4, 0x66, 0x60, 0x66, 0x61); else { b(4, 0xc8, R(40), 0, 0); b(1, 0xc9); }
		if (R(2)) b(4, 0x9c, 0x01, 0xe5, 0x9d);
	}
}
int main(int argc, char **argv)
{
	int tests = atoi(argv[1]), seed = argc > 2 ? atoi(argv[2]) : 1;
	long done = 0, slices = 0;
	for (int t = 0; t < tests; t++) {
		rs = seed * 1000003ull + t * 7919ull + 88172645463325252ull;
		for (int i = 0; i < 20; i++) R(2);
		for (u32 i = 0; i < MEM; i += 4) w32(i, i * 2654435761u);
		memset(mem + 0x1000, 0, 0x5000);
		for (int alt = 0; alt < 2; alt++) {
			u32 g = alt ? GB : GA;
			desc(g + 8, CODE, 0xffff, 0x9b, 0); desc(g + 0x10, 0, 0xffff, 0x93, 0); desc(g + 0x18, 0x8000, 0xffff, 0x93, 0);
			desc(g + 0x40, 0x50000, 0xffff, 0x93, 0);
			desc(g + 0x50, LA, 0x7ff, 0x82, 0); desc(g + 0x58, LB, 0x7ff, 0x82, 0);
			for (u32 s = 7; s < 0x7f8; s += 8) if (s < 0x3f || (s > 0x400 && s < 0x440)) desc(lin(s, alt), 0x40000 + 0x1230 * R(16) + (R(3) ? 0 : 0x100000), 0xffff, 0x93, 0);
			for (u32 s = 0x60; s < 0xa0; s += 8) desc(lin(s, alt), 0x40000 + 0x1230 * R(16) + (R(3) ? 0 : 0x100000), 0xffff, 0x93, 0);
			for (u32 i = 0; i < 4; i++) { desc(lin(0xa0 + 8 * i, alt), subbase(), 0xffff, 0x9b, 0); desc(lin(0x44 + 8 * i, alt), subbase(), 0xffff, 0x9b, 0); }
		}
		memcpy(mem + 0x100000, mem + 0x1000, 0x1000);		/* the other page for the GDTs */
		for (u32 i = 0; i < 8; i++) mem[0x100000 + 0x62 + 8 * i] ^= 0x35;
		for (u32 i = 0; i < 256; i++) { w32(IDT + 8 * i, 8 << 16 | 0xfff0); w32(IDT + 8 * i + 4, 0x8600); }
		for (u32 i = 0; i < 8; i++) { w32(IDT + 8 * (0x30 + i), csel() << 16 | (0x80 + 0x100 * R(4))); w32(IDT + 8 * (0x30 + i) + 4, R(2) ? 0x8600 : 0x8700); }
		memset(mem + 0x3800, 0, 64);
		w32(PTRS, 0x7ff | (GA << 16)); w32(PTRS + 8, 0x7ff | (GB << 16)); w32(PTRS + 16, 0x7ff | (IDT << 16));
		for (u32 i = 0; i < 1024; i++) w32(PT + 4 * i, i << 12 | 7);
		w32(PD, PT | 7);
		for (u32 a = SUB; a < SUB + 0x10000; a += 0x40) {	/* each place adds its own number to BP; 0 mod 100h RETF, 80h IRET */
			pc = mem + a; b(2, 0x81, 0xc5); w(a >> 4); b(1, (a & 0xff) >= 0x80 ? 0xcf : 0xcb);
		}
		for (u32 a = SUB; a < SUB + 0x10000; a += 0x40) { pc = mem + a + 16; b(2, 0x81, 0xc5); w(a >> 3); b(1, (a & 0xff) >= 0x80 ? 0xcf : 0xcb); }
		memset(mem + CODE, 0x90, 0x10000);
		pc = mem + CODE + 0xfff0; b(3, 0xfa, 0xf4, 0xf4);	/* faults end here */
		pc = mem + 0xffff0; b(5, 0xea, 0, 0, CODE >> 4 & 255, CODE >> 12);
		pc = mem + CODE;
		b(4, 0x31, 0xc0, 0x8e, 0xd8);				/* real mode: ds = 0, lgdt, lidt, pe */
		b(3, 0x0f, 0x01, 0x16); w(PTRS); b(3, 0x0f, 0x01, 0x1e); w(PTRS + 16);
		b(2, 0x66, 0xb8); d(PD); b(3, 0x0f, 0x22, 0xd8);
		b(5, 0xb8, 1, 0, 0x0f, 0x01); b(1, 0xf0);
		b(1, 0xea); w(pc - mem - CODE + 4); w(8);
		b(3, 0xb8, 0x10, 0); b(2, 0x8e, 0xd8); b(3, 0xb8, 0x18, 0); b(2, 0x8e, 0xd0); b(3, 0xbc, 0x00, 0x70);
		b(6, 0xb8, 0x50, 0, 0x0f, 0x00, 0xd0);
		while (pc < mem + CODE + 0x1400) insn(CODE);
		b(2, 0xf4, 0xf4);
		CPU_CB *cb;
		CPUI386 *cpu = cpui386_new(3, (char *)mem, MEM, &cb);
		cb->pic_read_irq = irq;
		u32 h = 2166136261u;
		int slice = R(3) ? 1000 : 1 + R(7);
		long last = -1;
		for (int k = 0; k < 6000 && cpui386_get_cycle(cpu) != last; k++) {
			last = cpui386_get_cycle(cpu);
			cpui386_step(cpu, slice);
			CPUI386_State s;
			cpui386_get_state(cpu, &s);
			for (unsigned i = 0; i < sizeof s / 4; i++) h = (h ^ ((u32 *)&s)[i]) * 16777619u;
			slices++;
		}
		done += cpui386_get_cycle(cpu);
		u32 hm = h;
		for (u32 i = 0; i < MEM; i += 4) hm = (hm ^ *(u32 *)(mem + i)) * 16777619u;
		CPUI386_State s;
		cpui386_get_state(cpu, &s);
		printf("%d: %ld instructions, state %08x memory %08x ends %04x:%04x bp %04x\n", t, cpui386_get_cycle(cpu), h, hm, s.seg[1], s.ip, s.gpr[5] & 0xffff);
		cpui386_delete(cpu);
	}
	printf("%ld instructions, %ld slices\n", done, slices);
	return 0;
}
