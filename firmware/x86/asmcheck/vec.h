/* vec.h: the test vector format, and "put a CPU into a state, run it, read the state": shared by gen.c and runtests.c.
 * README.md describes the format. Everything little-endian. */
#ifndef VEC_H
#define VEC_H
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define RAM	0x20000		/* guest memory; compared as a whole after every vector */
#define SLACK	64		/* an access that starts at the last byte may run on into this */
#define MAGIC	"VNBVEC5"

enum { F_IP = 8, F_FL, F_SEG, F_GDTB = 18, F_GDTL, F_IDTB, F_IDTL, F_CR0, F_CR2, F_CR3, NF };
static const char *const fname[NF] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "eip", "eflags",
	"es", "cs", "ss", "ds", "fs", "gs", "ldt", "tr", "gdtbase", "gdtlim", "idtbase", "idtlim", "cr0", "cr2", "cr3" };
typedef struct { uint32_t f[NF]; } St;

enum {	O_SLICE = 1,	/* one cpui386_step(cpu, steps) instead of steps times cpui386_step(cpu, 1) */
	O_IRQ = 2,	/* cpui386_raise_irq before the first step; the PIC answers with vector irq */
	O_PROBE = 4,	/* afterwards read one dword through each of ES CS SS DS FS GS: shows their hidden bases */
	O_LAX = 8,	/* the 386 manual asks for another result than the reference's: Rec.why says in what */
	O_UNDEF = 16,	/* Intel leaves the result itself undefined, not only flags */
	O_NATIVE = 32,	/* registers and flags only, 32-bit code: can be run on a real x86 (realcpu.c) */
	O_POST486 = 64 };	/* instruction that no 386 has */

typedef struct __attribute__((packed)) {
	char magic[8];
	uint32_t nvec, nname, nenv, imgsize;
} FileHdr;		/* then: image (imgsize), nenv x EnvRec, the vectors, nname x char[NAMELEN] */
#define NAMELEN 40
typedef struct __attribute__((packed)) { char name[12]; St st; uint8_t c16, pad[3]; } EnvRec;

typedef struct __attribute__((packed)) {
	uint16_t len;		/* of the whole record */
	uint16_t name, opt, undef;	/* undef: flag bits that Intel leaves undefined */
	uint8_t env, steps, ilen, irq;
	uint8_t cycles;		/* steps counted by cpui386_get_cycle */
	uint8_t exc;		/* exception raised in the last step that raised one, 0xff none (information) */
	uint16_t excerr;
	uint8_t nin, nio, why, man;	/* man: with why, the exception the manual asks for; 0xff none, 0xfe not recorded */
	uint16_t manerr;
	uint16_t nout;
	uint32_t inmask, outmask;	/* fields that differ from the environment's state / from the state before */
} Rec;	/* then: u32 per bit of inmask, u32 per bit of outmask, nin patches, nout changes (both: u32 addr | len << 24, bytes),
	 * nio x IoEv, and with O_PROBE 6 x u32 + u8 mask of the reads that worked */
/* where the reference is not a 386 (Rec.why) */
enum { W_NONE, W_CHECK, W_ERRHI, W_ORDER, W_TSS, W_BTX, W_UD, W_POPA, W_TF, NW };
static const char *const whyname[NW] = { "", "segment load, far transfer: type or privilege not checked", "far return: upper half of the pushed error code is not 0", "gate: target's present bit checked before its privilege",
	"task switch: bad TSS contents or limit not refused", "BTS/BTR/BTC: operand read twice", "#UD missing (0F 00 group in real, V86 mode) or after touching the operand", "POPA: ESP's slot skipped in the page check (CR2)", "TF set: no single-step trap" };
typedef struct __attribute__((packed)) { uint8_t kind; uint32_t addr, val; } IoEv;	/* kind: size | 16 write | 32 memory-mapped */

#ifndef VEC_FORMAT_ONLY
#include "i386.h"
#include <sys/mman.h>
#define MAXIO 200
static uint8_t *mem;		/* guest memory with an inaccessible page before and after */
static CPUI386 *cpu;
static IoEv io[MAXIO];
static int nio, recording;
static uint8_t irqvec;

static void ev(int kind, uint32_t a, uint32_t v)
{
	if (!recording) return;
	if (nio < MAXIO) { io[nio].kind = kind; io[nio].addr = a; io[nio].val = v; }
	nio++;
}
/* a port gives another value each time; a memory-mapped address always the same */
static uint32_t iov(uint32_t p) { uint32_t x = (p + 1) * 0x9e3779b1u + nio * 0x85ebca77u; return x ^ x >> 15; }
static uint32_t mmv(uint32_t a) { uint32_t x = (a ^ 0x5bd1e995u) * 0x9e3779b1u; return x ^ x >> 13; }
static u8 in8(void *o, int p) { u8 v = iov(p); ev(1, p, v); return v; }
static u16 in16(void *o, int p) { u16 v = iov(p); ev(2, p, v); return v; }
static u32 in32(void *o, int p) { u32 v = iov(p); ev(4, p, v); return v; }
static void out8(void *o, int p, u8 v) { ev(17, p, v); }
static void out16(void *o, int p, u16 v) { ev(18, p, v); }
static void out32(void *o, int p, u32 v) { ev(20, p, v); }
static int iostr(void *o, int p, uint8_t *b, int s, int n) { return 0; }	/* not taken: single accesses follow */
static u8 mr8(void *o, uword a) { u8 v = mmv(a); ev(33, a, v); return v; }
static u16 mr16(void *o, uword a) { u16 v = mmv(a); ev(34, a, v); return v; }
static u32 mr32(void *o, uword a) { u32 v = mmv(a); ev(36, a, v); return v; }
static void mw8(void *o, uword a, u8 v) { ev(49, a, v); }
static void mw16(void *o, uword a, u16 v) { ev(50, a, v); }
static void mw32(void *o, uword a, u32 v) { ev(52, a, v); }
static bool mwstr(void *o, uword a, uint8_t *b, int n) { return false; }
static int picread(void *o) { return irqvec; }

static void new_cpu(void)
{
	CPU_CB *cb;
	cpu = cpui386_new(3, (char *)mem, RAM, &cb);
	cb->pic_read_irq = picread;
	cb->io_read8 = in8; cb->io_read16 = in16; cb->io_read32 = in32;
	cb->io_write8 = out8; cb->io_write16 = out16; cb->io_write32 = out32;
	cb->io_read_string = iostr; cb->io_write_string = iostr;
	cb->iomem_read8 = mr8; cb->iomem_read16 = mr16; cb->iomem_read32 = mr32;
	cb->iomem_write8 = mw8; cb->iomem_write16 = mw16; cb->iomem_write32 = mw32;
	cb->iomem_write_string = mwstr;
}
static void new_mem(void)
{
	uint8_t *p = mmap(0, RAM + 0x20000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	mem = p + 0x10000;
	mprotect(mem, RAM + 0x4000, PROT_READ | PROT_WRITE);	/* 16 KB for page sizes up to that */
}

/* The hidden parts of the segment registers come from cpui386_load_seg, so they are what the descriptor tables in guest
 * memory (or real mode's selector * 16) say. set_state alone leaves flat 32-bit segments. Order: control registers, TR and
 * LDTR as protected mode, then VM, then CS first (it gives the privilege level). Returns 0 if a segment could not be loaded. */
static int put_state(const St *s)
{
	CPUI386_State c;
	int ok = 1;
	memset(&c, 0, sizeof c);
	for (int i = 0; i < 8; i++) { c.gpr[i] = s->f[i]; c.seg[i] = s->f[F_SEG + i]; }
	c.ip = s->f[F_IP]; c.flags = s->f[F_FL] & ~0x20000u;
	c.gdt_base = s->f[F_GDTB]; c.gdt_limit = s->f[F_GDTL]; c.idt_base = s->f[F_IDTB]; c.idt_limit = s->f[F_IDTL];
	c.cr0 = s->f[F_CR0]; c.cr2 = s->f[F_CR2]; c.cr3 = s->f[F_CR3];
	cpui386_reset(cpu);
	cpui386_set_state(cpu, &c);
	if (c.cr0 & 1) {	/* the TSS descriptor says busy, as it must afterwards; a CPU that checks LTR wants it available */
		uint8_t *t = mem + ((c.gdt_base + (c.seg[7] & 0xfff8) + 5) & (RAM - 1)), k = *t;
		if ((k & 0x1d) == 9) *t = k & ~2;
		ok &= cpui386_load_seg(cpu, 7, c.seg[7]);
		*t = k;
		 ok &= cpui386_load_seg(cpu, 6, c.seg[6]); }
	if (s->f[F_FL] & 0x20000) cpu_setflags(cpu, 0x20000, 0);
	static const uint8_t order[6] = { 1, 2, 3, 0, 4, 5 };
	for (int i = 0; i < 6; i++) ok &= cpui386_load_seg(cpu, order[i], c.seg[order[i]]);
	cpu_setexc(cpu, 0xff, 0);
	return ok;
}
static void get_state(St *s)
{
	CPUI386_State c;
	cpui386_get_state(cpu, &c);
	for (int i = 0; i < 8; i++) { s->f[i] = c.gpr[i]; s->f[F_SEG + i] = c.seg[i]; }
	s->f[F_IP] = c.ip; s->f[F_FL] = c.flags;
	s->f[F_GDTB] = c.gdt_base; s->f[F_GDTL] = c.gdt_limit; s->f[F_IDTB] = c.idt_base; s->f[F_IDTL] = c.idt_limit;
	s->f[F_CR0] = c.cr0; s->f[F_CR2] = c.cr2; s->f[F_CR3] = c.cr3;
}
/* returns the steps counted, or -1 if the state could not be set up */
static int run_state(const St *in, int steps, int opt, int irq, St *out)
{
	recording = 0; nio = 0; irqvec = irq;
	if (!put_state(in)) return -1;
	recording = 1;
	long c0 = cpui386_get_cycle(cpu);
	if (opt & O_IRQ) cpui386_raise_irq(cpu);
	if (opt & O_SLICE) cpui386_step(cpu, steps);
	else for (int i = 0; i < steps; i++) cpui386_step(cpu, 1);
	recording = 0;
	get_state(out);
	return (int)(cpui386_get_cycle(cpu) - c0);
}
static int probe(uint32_t *val)
{
	int m = 0;
	for (int i = 0; i < 6; i++) { val[i] = 0; if (cpu_load32(cpu, i, 0x2000, &val[i])) m |= 1 << i; else val[i] = 0; }
	return m;
}
#endif
#endif
