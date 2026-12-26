/* vgatrace.c : what the guest asks of the VGA. Linked into refbench2 with ld's --wrap (see build_trace.sh), nothing of tiny386 changed.
 * kill -USR1 <pid> writes the counts since the last one to vgatrace.txt (added at the end) and starts again. */
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <signal.h>
#include <string.h>
#include "vga.h"
static uint8_t *ram; static uint32_t ram_n;
static uint8_t seq[256], gfx[256], si, gi, ci, crt[256];
static struct { unsigned long n; uint16_t port; uint8_t idx, val; } out[512]; static int outs;
static struct { unsigned long calls, bytes; uint8_t mask, mode, func, sr, bits; uint32_t lo, hi; } mem[64]; static int mems;
static unsigned long reads, ins, behind; static volatile int want; static uint32_t rlo = ~0u, rhi;
static void dump(void)
{
	FILE *f = fopen("vgatrace.txt", "a"); unsigned long nz[4] = {0};
	want = 0; if (!f) return;
	fprintf(f, "--- memory writes (map mask, GC mode 5, GC rotate/function 3, set/reset enable 1, bit mask 8)\n");
	for (int i = 0; i < mems; i++) fprintf(f, "  mask %x mode %02x func %02x sr %02x bits %02x: %lu writes, %lu bytes, offsets %05x-%05x\n", mem[i].mask, mem[i].mode, mem[i].func, mem[i].sr, mem[i].bits, mem[i].calls, mem[i].bytes, mem[i].lo, mem[i].hi);
	fprintf(f, "  of these behind the picture (EA60 and up): %lu bytes;  byte reads: %lu, offsets %05x-%05x\n--- port reads: %lu; port writes (port.index=value x times)\n ", behind, reads, rlo, rhi, ins);
	for (int i = 0; i < outs; i++) { if (out[i].idx == 255) fprintf(f, " %03x=%02x x%lu", out[i].port, out[i].val, out[i].n); else fprintf(f, " %03x.%02x=%02x x%lu", out[i].port, out[i].idx, out[i].val, out[i].n); }
	for (uint32_t a = 0; a < 60000 && a * 4 + 3 < ram_n; a++) for (int p = 0; p < 4; p++) nz[p] += ram[a * 4 + p] != 0;
	fprintf(f, "\n--- bytes not zero in the picture, planes 0-3: %lu %lu %lu %lu\n", nz[0], nz[1], nz[2], nz[3]);
	fclose(f); outs = mems = 0; reads = ins = behind = 0; rlo = ~0u; rhi = 0;
}
static void on(int s) { (void)s; want = 1; }
VGAState *__real_vga_init(char *vga_ram, int n, uint8_t *fb, int w, int h);
VGAState *__wrap_vga_init(char *vga_ram, int n, uint8_t *fb, int w, int h) { ram = (void *)vga_ram; ram_n = n; signal(SIGUSR1, on); return __real_vga_init(vga_ram, n, fb, w, h); }
void __real_vga_ioport_write(VGAState *s, uint32_t a, uint32_t v);
void __wrap_vga_ioport_write(VGAState *s, uint32_t a, uint32_t v)
{
	int x = 255;
	if (a == 0x3c4) si = v; else if (a == 0x3ce) gi = v; else if (a == 0x3d4) ci = v;
	else if (a == 0x3c5) seq[x = si] = v; else if (a == 0x3cf) gfx[x = gi] = v; else if (a == 0x3d5) crt[x = ci] = v;
	if (a != 0x3c4 && a != 0x3ce && a != 0x3d4) {
		int i; for (i = 0; i < outs; i++) if (out[i].port == a && out[i].idx == x && out[i].val == (uint8_t)v) break;
		if (i < 512) { if (i == outs) { outs++; out[i].port = a; out[i].idx = x; out[i].val = v; out[i].n = 0; } out[i].n++; }
	}
	__real_vga_ioport_write(s, a, v);
}
uint32_t __real_vga_ioport_read(VGAState *s, uint32_t a);
uint32_t __wrap_vga_ioport_read(VGAState *s, uint32_t a) { if (want) dump(); ins++; return __real_vga_ioport_read(s, a); }
static void wr(uint32_t a, int len)
{
	int i; for (i = 0; i < mems; i++) if (mem[i].mask == seq[2] && mem[i].mode == gfx[5] && mem[i].func == gfx[3] && mem[i].sr == gfx[1] && mem[i].bits == gfx[8]) break;
	if (i == 64) return;
	if (i == mems) { mems++; memset(&mem[i], 0, sizeof mem[i]); mem[i].mask = seq[2]; mem[i].mode = gfx[5]; mem[i].func = gfx[3]; mem[i].sr = gfx[1]; mem[i].bits = gfx[8]; mem[i].lo = ~0u; }
	mem[i].calls++; mem[i].bytes += len; if (a < mem[i].lo) mem[i].lo = a; if (a + len - 1 > mem[i].hi) mem[i].hi = a + len - 1;
	if (a >= 60000) behind += len;
}
void __real_vga_mem_write(VGAState *s, uint32_t a, uint8_t v);
void __wrap_vga_mem_write(VGAState *s, uint32_t a, uint8_t v) { wr(a, 1); __real_vga_mem_write(s, a, v); }
void __real_vga_mem_write16(VGAState *s, uint32_t a, uint16_t v);
void __wrap_vga_mem_write16(VGAState *s, uint32_t a, uint16_t v) { wr(a, 2); __real_vga_mem_write16(s, a, v); }
void __real_vga_mem_write32(VGAState *s, uint32_t a, uint32_t v);
void __wrap_vga_mem_write32(VGAState *s, uint32_t a, uint32_t v) { wr(a, 4); __real_vga_mem_write32(s, a, v); }
bool __real_vga_mem_write_string(VGAState *s, uint32_t a, uint8_t *b, int n);
bool __wrap_vga_mem_write_string(VGAState *s, uint32_t a, uint8_t *b, int n) { bool r = __real_vga_mem_write_string(s, a, b, n); if (r) wr(a, n); return r; }
uint8_t __real_vga_mem_read(VGAState *s, uint32_t a);
uint8_t __wrap_vga_mem_read(VGAState *s, uint32_t a) { reads++; if (a < rlo) rlo = a; if (a > rhi) rhi = a; return __real_vga_mem_read(s, a); }
