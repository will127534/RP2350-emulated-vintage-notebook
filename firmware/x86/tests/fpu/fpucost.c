/* fpucost.c: Cortex-M33 instructions of single FPU instructions inside the running core (m33.sh): 256 copies of the instruction and a
 * jump back; memory operand at [1000h]. The loop's own cost for a NOP is shown first. */
#include "bare.h"
#include "vnb386_ext.h"
static u8 ram[1 << 20];
int main(int argc, char **argv)
{
	static const struct { const char *n; u8 len, b[8]; } t[] = {
		{ "NOP", 1, { 0x90 } }, { "ADD EAX,[m32]", 6, { 3, 5, 0, 0x10 } }, { "WAIT", 1, { 0x9b } }, { "FNOP", 2, { 0xd9, 0xd0 } }, { "FLD ST0 + FSTP ST0", 4, { 0xd9, 0xc0, 0xdd, 0xd8 } },
		{ "FXCH", 2, { 0xd9, 0xc9 } }, { "FLD m32 + FSTP ST0", 8, { 0xd9, 5, 0, 0x10, 0, 0, 0xdd, 0xd8 } }, { "FLD m64 + FSTP ST0", 8, { 0xdd, 5, 0x10, 0x10, 0, 0, 0xdd, 0xd8 } },
		{ "FILD m16 + FSTP ST0", 8, { 0xdf, 5, 0, 0x10, 0, 0, 0xdd, 0xd8 } }, { "FST m32", 6, { 0xd9, 0x15, 0x20, 0x10 } }, { "FST m64", 6, { 0xdd, 0x15, 0x20, 0x10 } }, { "FIST m32", 6, { 0xdb, 0x15, 0x20, 0x10 } },
		{ "FBLD + FSTP ST0", 8, { 0xdf, 0x25, 0x30, 0x10, 0, 0, 0xdd, 0xd8 } },
		{ "FADD ST0,ST1", 2, { 0xd8, 0xc1 } }, { "FSUBR ST0,ST1", 2, { 0xd8, 0xe9 } }, { "FADD m64", 6, { 0xdc, 5, 0x10, 0x10 } }, { "FMUL ST0,ST2", 2, { 0xd8, 0xca } }, { "FMUL m64", 6, { 0xdc, 0xd, 0x18, 0x10 } }, { "FDIV ST0,ST2", 2, { 0xd8, 0xf2 } },
		{ "FCOM ST1", 2, { 0xd8, 0xd1 } }, { "FNSTSW AX", 2, { 0xdf, 0xe0 } }, { "FSQRT", 2, { 0xd9, 0xfa } }, { "FRNDINT", 2, { 0xd9, 0xfc } }, { "FPREM", 2, { 0xd9, 0xf8 } },
		{ "FSIN", 2, { 0xd9, 0xfe } }, { "FCOS", 2, { 0xd9, 0xff } }, { "FPTAN + FSTP ST0", 4, { 0xd9, 0xf2, 0xdd, 0xd8 } }, { "FLD ST2 + FPATAN", 4, { 0xd9, 0xc2, 0xd9, 0xf3 } },
		{ "FLD ST2 + FYL2X", 4, { 0xd9, 0xc2, 0xd9, 0xf1 } }, { "F2XM1", 2, { 0xd9, 0xf0 } }, { "FNSAVE + FRSTOR", 12, { 0xdd, 0x35, 0, 0x20, 0, 0, 0xdd, 0x25, 0, 0x20 } } };
	static const double m[] = { 1.2345678901234, 0.99999 };
	CPU_CB *cb; CPUI386 *cpu = cpui386_new(3, (char *)ram, sizeof ram, &cb);
	float f = 1.25f; memcpy(ram + 0x1000, &f, 4); memcpy(ram + 0x1010, m, 16);
	for (int i = 0; i < 9; i++) ram[0x1030 + i] = 0x37;
	cpui386_enable_fpu(cpu); counters_start();
	for (unsigned k = 0; k < sizeof t / sizeof t[0]; k++) {
		CPUI386_State s; memset(&s, 0, sizeof s); s.cr0 = 1; s.flags = 2; s.ip = 0x8000; for (int i = 0; i < 8; i++) s.seg[i] = 8;
		u8 *q = ram + 0x8000; static const u8 init[] = { 0xdb, 0xe3, 0xd9, 0xe8, 0xd9, 0xe9, 0xd9, 0xec, 0xd9, 0xeb, 0xd8, 0xc9 };	/* FINIT FLD1 FLDL2T FLDLG2 FLDPI FMUL */
		memcpy(q, init, sizeof init); q += sizeof init; u8 *l = q;
		for (int i = 0; i < 256; i++) { memcpy(q, t[k].b, t[k].len); q += t[k].len; }
		*q++ = 0xe9; int d = l - (q + 4); memcpy(q, &d, 4);
		cpui386_set_state(cpu, &s); cpui386_step(cpu, 6);
		int per = strstr(t[k].n, " + ") ? 2 : 1; uint64_t a[2], b[2];
		cpui386_step(cpu, 256 * per + 1);
		counters(a); cpui386_step(cpu, 4 * (256 * per + 1)); counters(b);
		printf("%-22s %6u\n", t[k].n, (unsigned)((b[0] - a[0]) / 1024));
	}
	return 0;
}
