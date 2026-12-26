/* record.c: linked like steptime.c into the repeatable PC with our core. REC=file: everything the CPU receives from outside
 * is written there: RAM at the start, every slice, interrupt, port and video memory read. replay.c gives it back to the CPU
 * alone, without any device: a benchmark that needs only the core, 8 MB and the file (a Linux computer, ARM code on a 64-bit Arm Linux computer, or the board).
 * Stream: u32 words: 'R386', RAM size, number of slices, the RAM, then the values in the order the CPU asked for them.
 * REC_TO = instruction count at which to stop. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vnb386.h"
void __real_cpui386_step(CPUI386 *cpu, int n);
static FILE *f;
static CPU_CB o;		/* the real callbacks */
static unsigned long to = ~0ul;
static u32 slices;
static void w(u32 v) { fwrite(&v, 4, 1, f); }
static int c_irq(void *p) { int v = o.pic_read_irq(p); w(v); return v; }
static u8 c_i8(void *p, int a) { u8 v = o.io_read8(p, a); w(v); return v; }
static u16 c_i16(void *p, int a) { u16 v = o.io_read16(p, a); w(v); return v; }
static u32 c_i32(void *p, int a) { u32 v = o.io_read32(p, a); w(v); return v; }
static u8 c_m8(void *p, uword a) { u8 v = o.iomem_read8(p, a); w(v); return v; }
static u16 c_m16(void *p, uword a) { u16 v = o.iomem_read16(p, a); w(v); return v; }
static u32 c_m32(void *p, uword a) { u32 v = o.iomem_read32(p, a); w(v); return v; }
static int c_is(void *p, int a, uint8_t *b, int size, int count)
{
	int n = o.io_read_string(p, a, b, size, count);
	w(n);
	if (n > 0) { u32 len = n * size, pad = (len + 3) & ~3u; fwrite(b, 1, len, f); fwrite("\0\0\0", 1, pad - len, f); }
	return n;
}
static int c_os(void *p, int a, uint8_t *b, int size, int count) { int n = o.io_write_string(p, a, b, size, count); w(n); return n; }
static void done(void)
{
	if (!f) return;
	w(0xffffffffu);
	u32 h = 0;
	fseek(f, 8, SEEK_SET);
	w(slices);
	fclose(f);
	f = NULL;
	(void)h;
}
void __wrap_cpui386_step(CPUI386 *cpu, int n)
{
	static int init;
	if (!init) {
		init = 1;
		const char *name = getenv("REC");
		if (getenv("REC_TO")) to = strtoul(getenv("REC_TO"), 0, 0);
		if (name && (f = fopen(name, "wb"))) {
			static char buf[1 << 20];
			setvbuf(f, buf, _IOFBF, sizeof buf);
			w(0x36383352); w(cpu->mem_last + 1); w(0);
			fwrite(cpu->mem, 1, cpu->mem_last + 1, f);
			o = cpu->cb;
			CPU_CB *c = &cpu->cb;
			c->pic_read_irq = c_irq;
			c->io_read8 = c_i8; c->io_read16 = c_i16; c->io_read32 = c_i32;
			c->iomem_read8 = c_m8; c->iomem_read16 = c_m16; c->iomem_read32 = c_m32;
			if (o.io_read_string) c->io_read_string = c_is;
			if (o.io_write_string) c->io_write_string = c_os;
			atexit(done);
		}
	}
	if (f && (unsigned long)cpui386_get_cycle(cpu) >= to) {
		done();
		cpu->cb = o;
	}
	if (f) { w(n | (cpu->intr ? 0x80000000u : 0)); slices++; }
	__real_cpui386_step(cpu, n);
}
