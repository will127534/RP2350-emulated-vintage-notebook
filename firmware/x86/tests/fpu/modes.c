/* modes.c: real mode, V86-less: the environment in its real-mode layouts, #NM with every EM/TS/MP, WAIT, and lazy switching by TS.
 * Built twice, with our core and with tiny386's (modes.sh); both print the same but for the pointers, which tiny386 does not keep. */
#include <stdio.h>
#include <string.h>
#include "i386.h"
static u8 m[1 << 20];
static u8 *q;
static void c(const char *h) { unsigned x; while (sscanf(h, "%x", &x) == 1) { *q++ = x; h += 2; while (*h == ' ') h++; } }
static void dump(const char *t, u32 a, int n, int step) { printf("%s", t); for (int i = 0; i < n; i += step) printf(step == 2 ? " %04x" : " %08x", step == 2 ? *(u16 *)(m + a + i) : *(u32 *)(m + a + i)); printf("\n"); }
int main(void)
{
	CPU_CB *cb; CPUI386 *cpu = cpui386_new(3, (char *)m, sizeof m, &cb);
	cpui386_enable_fpu(cpu); cpui386_reset(cpu);
	/* INT 7 at 0:600: count, remember SP's return IP, clear TS and EM; INT 10h at 0:640: count and FNCLEX */
	*(u32 *)(m + 7 * 4) = 0x600; *(u32 *)(m + 16 * 4) = 0x640;
	q = m + 0x600; c("50 55 89 e5 2e ff 06 00 07 8b 46 04 2e a3 02 07 0f 20 c0 24 f3 0f 22 c0 5d 58 cf");
	q = m + 0x640; c("2e ff 06 04 07 db e2 cf");
	q = m + 0xffff0; c("ea 00 00 00 10");		/* jmp 1000:0 */
	q = m + 0x10000;
	c("31 c0 8e d0 bc 00 50 b8 00 20 8e d8 db e3 d9 e8 d9 eb d9 ee df 06 00 01");	/* ss:sp 0:5000, ds 2000; fninit; fld1; fldpi; fldz; fild [100h] */
	*(u16 *)(m + 0x20100) = 0x1234;
	c("d9 36 00 02 66 d9 36 40 02 66 67 d9 35 80 02 00 00");			/* fnstenv: 16, 32 bits, and with a 32-bit address */
	c("d9 e0 dd 36 00 03 d9 e8 dd 26 00 03 66 dd 36 80 03 66 dd 26 80 03 dd 36 00 04");	/* fchs fnsave fld1 frstor; 32-bit fnsave frstor; fnsave */
	c("f4");
	for (int i = 0; i < 100; i++) cpui386_step(cpu, 1);
	dump("env 16 real", 0x20200, 14, 2); dump("env 32 real", 0x20240, 28, 4); dump("env 32 real", 0x20280, 28, 4);
	dump("save 16", 0x20300, 94, 2); dump("save 32", 0x20380, 108, 4); dump("save 16", 0x20400, 94, 2);
	for (int k = 0; k < 8; k++) for (int w = 0; w < 5; w++) {	/* CR0 bits MP EM TS = k; WAIT, FLD1, FNINIT, FNSTSW AX, FLD [mem] */
		static const char *n[] = { "9b", "d9 e8", "db e3", "df e0", "dd 06 00 01" }, *nm[] = { "wait", "fld1", "fninit", "fnstsw", "fld m64" };
		char s[80]; CPUI386_State st;
		cpui386_reset(cpu); *(u32 *)(m + 0x700) = 0; q = m + 0x10000;
		sprintf(s, "31 c0 8e d0 bc 00 50 b8 00 20 8e d8 db e3 0f 20 c0 24 f0 0c %02x 0f 22 c0 bb 11 11 %s bb 22 22 f4", k << 1, n[w]); c(s);
		cpui386_step(cpu, 1); for (int i = 0; i < 60; i++) cpui386_step(cpu, 1);
		cpui386_get_state(cpu, &st);
		printf("MP%d EM%d TS%d %-7s: INT 7 %u times, from ip %04x, cr0 after %x, bx %04x\n", k & 1, k >> 1 & 1, k >> 2, nm[w], *(u16 *)(m + 0x700), *(u16 *)(m + 0x702), st.cr0 & 31, st.gpr[3]);
	}
	return 0;
}
