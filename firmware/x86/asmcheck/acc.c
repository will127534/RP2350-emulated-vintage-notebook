/* acc.c: reads the private state of one build of the core, by field name. See acc.h */
#include "vnb386.h"
#include <string.h>
#include "acc.h"
void acc_get(CPUI386 *cpu, u32 *a)
{
	CPUI386_State s;
	cpui386_get_state(cpu, &s);		/* EIP and EFLAGS as the core itself gives them */
	for (int i = 0; i < 8; i++) {
		Seg *g = &cpu->seg[i];
		a[A_GPR + i] = cpu->r[i].d;
		a[A_SEG + i * 4] = g->sel; a[A_SEG + i * 4 + 1] = g->base; a[A_LIMIT + i] = g->limit;
		/* Without STRICT a limit is only ever asked whether it is 0 in a segment with a null selector, and a core may leave it stale
		 * otherwise (the present one does). LDTR's and TR's limits are used. */
		a[A_SEG + i * 4 + 2] = i >= LDT ? g->limit : g->limit == 0 && !(g->sel & ~3u) ? 0 : 1;
		a[A_SEG + i * 4 + 3] = g->attr;
		a[A_DR + i] = cpu->dr[i];
	}
	a[A_EIP] = s.ip; a[A_FL] = s.flags;
	a[A_CR0] = cpu->cr0; a[A_CR2] = cpu->cr2; a[A_CR3] = cpu->cr3;
	a[A_GDTB] = cpu->gdt_base; a[A_GDTL] = cpu->gdt_limit; a[A_IDTB] = cpu->idt_base; a[A_IDTL] = cpu->idt_limit;
	a[A_CPL] = cpu->cpl; a[A_HALT] = cpu->halt; a[A_INTR] = cpu->intr;
	a[A_EXC] = cpu->excno; a[A_ERR] = cpu->excerr;
	a[A_CYC] = cpui386_get_cycle(cpu);
}
/* Does this file see the structure as the core does (same switches)? Called right after cpui386_new; leaves a reset CPU. */
const char *acc_check(CPUI386 *cpu, CPU_CB *cb, void *mem)
{
	const char *bad = 0;
	CPUI386_State s;
	if (cb != &cpu->cb) bad = "cb";
	if (cpu->mem != mem) bad = "mem";
	memset(&s, 0, sizeof s);
	for (int i = 0; i < 8; i++) s.gpr[i] = 0x1111 * (i + 1);
	s.ip = 0x7654; s.flags = 2; s.cr2 = 0x22220000; s.cr3 = 0x33330000;
	s.gdt_base = 0x44440; s.gdt_limit = 0x444; s.idt_base = 0x55550; s.idt_limit = 0x555;
	cpui386_set_state(cpu, &s);
	cpui386_load_seg(cpu, 5, 0x6667);
	cpui386_set_gpr(cpu, 7, 0x77778888);
	cpui386_raise_irq(cpu);
	if (cpu->r[7].d != 0x77778888 || cpu->r[1].d != 0x2222) bad = "r";
	if (cpu->cr2 != s.cr2 || cpu->cr3 != s.cr3 || cpu->cr0) bad = "cr2, cr3";
	if (cpu->gdt_base != s.gdt_base || cpu->gdt_limit != s.gdt_limit || cpu->idt_base != s.idt_base || cpu->idt_limit != s.idt_limit) bad = "gdt, idt";
	if (cpu->seg[5].sel != 0x6667 || cpu->seg[5].base != 0x66670) bad = "seg";
	if (!cpu->intr || cpu->halt) bad = "intr, halt";
	cpu->intr = false;
	cpui386_reset(cpu);
	return bad;
}
