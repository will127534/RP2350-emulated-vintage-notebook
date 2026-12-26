/* pack.c: turn a recording of ../cpu/record.c into the small form the board firmware reads from flash.
 * pack <in.rec> <out.pak> [instructions per checkpoint, default 10000000]. Runs the recording on our core while doing it.
 * Form: Pak header, Cp[ncp], page list {u32 page, 4096 bytes}[npages], then the byte stream: a slice is a u16 (bit 15 = interrupt
 * line), an irq number or byte read a u8, word u16, dword u32, string count s32 followed by its bytes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "i386.h"
#include "bench.h"
static u32 *f; static const u32 *p; static u8 *out, *o;
static u32 next(void) { return *p++; }
static void put(u32 v, int n) { memcpy(o, &v, n); o += n; }
static int irq(void *x) { u32 v = next(); put(v, 1); return v; }
static u8 r8(void *x, int a) { u8 v = next(); put(v, 1); return v; }
static u16 r16(void *x, int a) { u16 v = next(); put(v, 2); return v; }
static u32 r32(void *x, int a) { u32 v = next(); put(v, 4); return v; }
static u8 m8(void *x, uword a) { return r8(x, 0); }
static u16 m16(void *x, uword a) { return r16(x, 0); }
static u32 m32(void *x, uword a) { return r32(x, 0); }
static void w8(void *x, int a, u8 v) {} static void w16(void *x, int a, u16 v) {} static void w32(void *x, int a, u32 v) {}
static void n8(void *x, uword a, u8 v) {} static void n16(void *x, uword a, u16 v) {} static void n32(void *x, uword a, u32 v) {}
static int is(void *x, int a, uint8_t *b, int size, int count)
{
	int n = next();
	put(n, 4);
	if (n > 0) { memcpy(b, p, n * size); memcpy(o, p, n * size); o += n * size; p += (n * size + 3) / 4; }
	return n;
}
static int os(void *x, int a, uint8_t *b, int size, int count) { int n = next(); put(n, 4); return n; }
static bool ms(void *x, uword a, uint8_t *b, int len) { return true; }
static void hashes(CPUI386 *cpu, u32 *mem, u32 size, Cp *c, u32 slice, int full)
{
	CPUI386_State s; u32 h = 2166136261u;
	cpui386_get_state(cpu, &s);
	for (int i = 0; i < 8; i++) h = (h ^ s.gpr[i]) * 16777619u;
	h = (h ^ s.ip) * 16777619u; h = (h ^ s.flags) * 16777619u;
	c->reghash = h; c->slice = slice; c->insn = cpui386_get_cycle(cpu); c->off = o - out;
	for (u32 i = 0; i < size / 4; i++) h = (h ^ mem[i]) * 16777619u;
	c->memhash = h;
}
int main(int argc, char **argv)
{
	long every = argc > 3 ? atol(argv[3]) : 10000000, len;
	FILE *fi = fopen(argv[1], "rb"); fseek(fi, 0, SEEK_END); len = ftell(fi); rewind(fi);
	f = malloc(len); if (fread(f, 1, len, fi) != (size_t)len) return 1;
	u32 size = f[1], slices = f[2]; char *mem = malloc(size);
	memcpy(mem, f + 3, size);
	Pak h = { PAK_MAGIC, size, slices }; static Cp cp[64];
	out = o = malloc(len);
	p = f + 3 + size / 4;
	CPU_CB *cb; CPUI386 *cpu = cpui386_new(3, mem, size, &cb);
	cb->pic_read_irq = irq; cb->io_read8 = r8; cb->io_read16 = r16; cb->io_read32 = r32;
	cb->io_write8 = w8; cb->io_write16 = w16; cb->io_write32 = w32; cb->io_read_string = is; cb->io_write_string = os;
	cb->iomem_read8 = m8; cb->iomem_read16 = m16; cb->iomem_read32 = m32;
	cb->iomem_write8 = n8; cb->iomem_write16 = n16; cb->iomem_write32 = n32; cb->iomem_write_string = ms;
	u32 maxs = 0;
	for (u32 i = 0; i < slices; i++) {
		if (cpui386_get_cycle(cpu) >= (long)h.ncp * every) hashes(cpu, (u32 *)mem, size, &cp[h.ncp++], i, 1);
		u32 n = next(); u8 *b = o;
		if ((n & 0x7fffffff) > 0x7fff) { printf("slice of %u\n", n); return 1; }
		put((n & 0x7fff) | n >> 31 << 15, 2);
		if (n >> 31) cpui386_raise_irq(cpu);
		cpui386_step(cpu, n & 0x7fffffff);
		if (o - b > maxs) maxs = o - b;
	}
	hashes(cpu, (u32 *)mem, size, &cp[h.ncp++], slices, 1);
	if (next() != 0xffffffffu) { printf("OUT OF STEP\n"); return 1; }
	FILE *fo = fopen(argv[2], "wb"); const u8 *ram = (u8 *)(f + 3); static u8 z[4096];
	for (u32 i = 0; i < size; i += 4096) h.npages += memcmp(ram + i, z, 4096) != 0;
	h.stream = sizeof h + h.ncp * sizeof(Cp) + h.npages * 4100;
	h.streamlen = o - out;
	fwrite(&h, sizeof h, 1, fo); fwrite(cp, sizeof(Cp), h.ncp, fo);
	for (u32 i = 0; i < size; i += 4096) if (memcmp(ram + i, z, 4096)) { u32 n = i >> 12; fwrite(&n, 4, 1, fo); fwrite(ram + i, 4096, 1, fo); }
	fwrite(out, 1, h.streamlen, fo); fclose(fo);
	printf("%u slices, %u pages, stream %u bytes, longest slice %u bytes, %u checkpoints, end hash %08x\n", slices, h.npages, h.streamlen, maxs, h.ncp, cp[h.ncp - 1].memhash);
	return 0;
}
