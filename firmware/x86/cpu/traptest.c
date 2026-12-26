/* traptest.c: single step (TF) and vnb386_current_ip, in real mode. gcc -O1 -I. -I../include -o traptest traptest.c vnb386.c */
#include <stdio.h>
#include <string.h>
#include "vnb386_ext.h"
static u8 mem[0x110000];
static CPUI386 *cpu;
static u32 seen_ip;
static void out8(void *o, int p, u8 v) { (void)o; (void)p; (void)v; seen_ip = vnb386_current_ip(cpu, NULL); }
int main(void)
{
	/* handler at 0:600: bp=sp; ax=[bp+2 or so] is saved: push ax; push bp; mov bp,sp; mov ax,[bp+4]; stosw; pop bp; pop ax; iret */
	static const u8 h[] = { 0x50, 0x55, 0x89, 0xe5, 0x8b, 0x46, 0x04, 0xab, 0x5d, 0x58, 0xcf };
	static const u8 hi[] = { 0xcf };			/* INT 21h handler */
	static const u8 c[] = {
		0x9c, 0x58, 0x0d, 0x00, 0x01, 0x50, 0x9d,	/* 700 pushf; pop ax; or ax,100; push ax; popf */
		0x90,						/* 707 nop: traced, trap at 708 */
		0xe6, 0x80,					/* 708 out 80,al: trap at 70a */
		0x8e, 0xd3,					/* 70a mov ss,bx: no trap after it */
		0x90,						/* 70c nop: trap at 70d */
		0xcd, 0x21,					/* 70d int 21: not traced itself; the handler runs untraced; its IRET sets TF again */
		0x90,						/* 70f nop: trap at 710 */
		0xeb, 0x02, 0x90, 0x90,				/* 710 jmp 714: trap at 714 */
		0x9c, 0x58, 0x25, 0xff, 0xfe, 0x50, 0x9d,	/* 714 .. popf clears TF: traps at 715 716 719 71a 71b (popf is still traced) */
		0x90, 0xf4 };
	static const u16 want[] = { 0x708, 0x70a, 0x70d, 0x710, 0x714, 0x715, 0x716, 0x719, 0x71a, 0x71b };
	int bad = 0;
	for (int slice = 1; slice <= 100; slice += 99) {	/* one at a time, and all in one go */
		CPU_CB *cb;
		memset(mem, 0, sizeof mem);
		cpu = cpui386_new(3, (char *)mem, sizeof mem, &cb);
		cb->io_write8 = out8;
		mem[4] = 0x00; mem[5] = 0x06; mem[0x84] = 0x80; mem[0x85] = 0x06;
		memcpy(mem + 0x600, h, sizeof h); memcpy(mem + 0x680, hi, 1); memcpy(mem + 0x700, c, sizeof c);
		static const u8 j[] = { 0xea, 0x00, 0x07, 0x00, 0x00 };
		memcpy(mem + 0xffff0, j, 5);
		cpui386_set_gpr(cpu, 4, 0x500); cpui386_set_gpr(cpu, 7, 0x900);
		for (int i = 0; i < 300; i++) cpui386_step(cpu, slice);
		CPUI386_State s;
		cpui386_get_state(cpu, &s);
		int n = (s.gpr[7] - 0x900) / 2;
		printf("slice %d: %d traps:", slice, n);
		for (int i = 0; i < n; i++) printf(" %x", mem[0x900 + 2 * i] | mem[0x901 + 2 * i] << 8);
		printf("; OUT seen at %x; ends at %x\n", (unsigned)seen_ip, (unsigned)s.ip);
		if (n != 10 || memcmp(mem + 0x900, want, sizeof want) || seen_ip != 0x708 || s.ip != 0x71d) bad = 1;
		cpui386_delete(cpu);
	}
	puts(bad ? "FAILED" : "ok");
	return bad;
}
