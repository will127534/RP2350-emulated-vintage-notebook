/* flatfuzz [seed] [rounds]: the flat path against vnbvga without it. Two VGAs get the same register writes and memory accesses, starting
 * from what VNBMONO.DRV leaves (mode 6Ah, map mask 1); one may go flat, and its "CPU" then uses the buffer directly, as vnb386 does, or by
 * vnbvga's functions, as the BIOS does. Compared: every read, the panel's picture after every drawing, all of video memory and
 * the registers. The latch cannot be known after direct reads: it is handed over when the path is left (README). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../vnbvga.h"
static uint32_t rs = 1;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static vnbvga_t a, b;
static uint32_t va[0x10000], vb[0x10000], flat[0x4000];
static uint8_t pa[60000], pb[60000], *host;
static long enters, leaves, by[4][256], direct;
static void map(void *x, uint8_t *h) { (void)x; host = h; if (h) enters++; else { leaves++; b.latch = a.latch; b.stale = 1; } }
static void out(int p, int x)
{
	int on = host != 0;
	vnbvga_out(&a, p, x); vnbvga_out(&b, p, x);
	if (on && !host) by[p == 0x3c5 ? 0 : p == 0x3cf ? 1 : p == 0x3d5 ? 2 : 3][p == 0x3c5 ? b.sr_index : p == 0x3cf ? b.gr_index : p == 0x3d5 ? b.cr_index : p & 255]++;
}
static void ix(int p, int i, int x) { out(p, i); out(p + 1, x); }
static void ar(int i, int x) { vnbvga_in(&a, 0x3da); vnbvga_in(&b, 0x3da); out(0x3c0, i); out(0x3c0, x); vnbvga_in(&a, 0x3da); vnbvga_in(&b, 0x3da); out(0x3c0, 0x20); }
static void mono(void)
{
	static const uint8_t cr[][2] = { { 0x11, 0 }, { 1, 99 }, { 7, 0xf0 }, { 9, 0x60 }, { 0x12, 0x57 }, { 0x13, 50 }, { 0x17, 0xe3 }, { 0x18, 0xff }, { 0x0c, 0 }, { 0x0d, 0 } };
	static const uint8_t gr[9] = { 0, 0, 0, 0, 0, 0, 5, 15, 255 };
	out(0x3c2, 0xe3);
	ix(0x3c4, 1, 1); ix(0x3c4, 4, 6); ix(0x3c4, 2, 1);
	for (int i = 0; i < 10; i++) ix(0x3d4, cr[i][0], cr[i][1]);
	for (int i = 0; i < 9; i++) ix(0x3ce, i, gr[i]);
	for (int i = 0; i < 16; i++) ar(i, i & 1 ? 0x3f : 0);
	ar(0x10, 1); ar(0x12, 15); ar(0x13, 0); ar(0x14, 0);
	out(0x3c6, 255);
	for (int i = 0; i < 64; i += 63) { out(0x3c8, i); for (int k = 0; k < 3; k++) out(0x3c9, i); }
}
int main(int argc, char **argv)
{
	rs = argc > 1 ? atoi(argv[1]) * 2654435761u | 1 : 1;
	int rounds = argc > 2 ? atoi(argv[2]) : 20000;
	long acc = 0, badr = 0, badv = 0, badp = 0, badreg = 0, pics = 0, flatpics = 0;
	vnbvga_init(&a, (uint8_t *)va, sizeof va); vnbvga_init(&b, (uint8_t *)vb, sizeof vb);
	vnbvga_set_flat(&b, (uint8_t *)flat, map, 0);
	for (int r = 0; r < rounds; r++) {
		if (r == 0 || rnd() % 6 == 0) mono();
		else if (rnd() % 3 == 0) switch (rnd() % 9) {		/* one or two registers away from it, or no difference at all */
		case 0: ix(0x3c4, 2, rnd()); break;
		case 1: case 2: ix(0x3ce, rnd() % 9, rnd() & 1 ? rnd() : 0); break;
		case 3: { static const uint8_t k[] = { 1, 7, 9, 12, 13, 0x12, 0x13, 0x17, 0x18, 0x0e, 0x0f, 0x0a }; ix(0x3d4, k[rnd() % 12], rnd()); break; }
		case 4: ar(rnd() % 0x15, rnd() & 63); break;
		case 5: out(0x3c8, rnd()); for (int i = 0; i < 3; i++) out(0x3c9, rnd()); break;
		case 6: ix(0x3c4, rnd() % 5, rnd()); break;
		case 7: out(rnd() & 1 ? 0x3c6 : 0x3c2, rnd() % 3 ? 0xe3 : rnd()); break;
		case 8: if (rnd() % 8 == 0) { static const uint16_t w[][2] = { { 1, 800 }, { 2, 600 }, { 3, 4 }, { 4, 1 }, { 4, 0 } }; for (int i = rnd() % 5, n = 4 + rnd() % 2; i < n; i++) {
				vnbvga_vbe_out(&a, 0x1ce, w[i][0]); vnbvga_vbe_out(&b, 0x1ce, w[i][0]); vnbvga_vbe_out(&a, 0x1cf, w[i][1]); vnbvga_vbe_out(&b, 0x1cf, w[i][1]); } } break;
		}
		for (int i = rnd() % 60; i--; acc++) {
			uint32_t ad = 0xa0000 + (rnd() % 8 ? rnd() & 0xffff : rnd() & 0x1ffff), x = rnd(), o = ad - 0xa0000, n = 1 << rnd() % 3;
			if (rnd() % 4 == 0) for (int k = rnd() % 20; k--;) vnbvga_flat_poll(&b);
			if (host && o + n <= 0x10000 && rnd() % 4) {		/* the CPU itself */
				direct++;
				if (rnd() & 1) { memcpy(host + o, &x, n); if (n == 1) vnbvga_mem_write(&a, ad, x); else if (n == 2) vnbvga_mem_write16(&a, ad, x); else vnbvga_mem_write32(&a, ad, x); }
				else { x = 0; memcpy(&x, host + o, n); if (x != (n == 1 ? vnbvga_mem_read(&a, ad) : n == 2 ? vnbvga_mem_read16(&a, ad) : vnbvga_mem_read32(&a, ad))) badr++; b.latch = a.latch; b.stale = 1; }
			} else switch (rnd() % 8) {
			case 0: vnbvga_mem_write(&a, ad, x); vnbvga_mem_write(&b, ad, x); break;
			case 1: vnbvga_mem_write16(&a, ad, x); vnbvga_mem_write16(&b, ad, x); break;
			case 2: vnbvga_mem_write32(&a, ad, x); vnbvga_mem_write32(&b, ad, x); break;
			case 3: badr += vnbvga_mem_read(&a, ad) != vnbvga_mem_read(&b, ad); break;
			case 4: badr += vnbvga_mem_read32(&a, ad) != vnbvga_mem_read32(&b, ad); break;
			case 5: vnbvga_mem_fill(&a, ad, x, n, x % 500); vnbvga_mem_fill(&b, ad, x, n, x % 500); break;
			case 6: { uint8_t t[2][600]; int k = x % 600; vnbvga_mem_read_run(&a, ad, t[0], k); vnbvga_mem_read_run(&b, ad, t[1], k); badr += memcmp(t[0], t[1], k) != 0;
				vnbvga_mem_write_run(&a, 0xa0000 + (x >> 16), t[0], k); vnbvga_mem_write_run(&b, 0xa0000 + (x >> 16), t[1], k); break; }
			case 7: vnbvga_mem_copy(&a, ad, 0xa0000 + (x >> 16), n, x % 300, x >> 9 & 1); vnbvga_mem_copy(&b, ad, 0xa0000 + (x >> 16), n, x % 300, x >> 9 & 1); break;
			}
		}
		if (rnd() % 3 == 0) {
			if (rnd() % 64 == 0) { static const int op[] = { 0, 1, 17, 32, 33, 256 }; a.opt = b.opt = op[rnd() % 6]; }
			vnbvga_render_1bpp(&a, pa, 800, 600, 100); vnbvga_render_1bpp(&b, pb, 800, 600, 100);
			pics++; flatpics += b.flat_on;
			if (memcmp(pa, pb, 60000)) { if (badp++ < 5) printf("picture, round %d, flat %d\n", r, b.flat_on); memcpy(pb, pa, 60000); b.force = 1; }
		}
		if (rnd() % 8 == 0) {
			vnbvga_flat_sync(&b);
			if (memcmp(va, vb, sizeof va)) { if (badv++ < 5) { int k = 0; while (va[k] == vb[k]) k++; printf("memory, round %d, flat %d, at %x: %08x %08x\n", r, b.flat_on, k, va[k], vb[k]); }
				memcpy(vb, va, sizeof va); if (host) for (int k = 0; k < 0x10000; k++) host[k] = va[k]; }
			badreg += memcmp(a.sr, b.sr, 8) || memcmp(a.gr, b.gr, 16) || memcmp(a.cr, b.cr, 0x19) || memcmp(a.ar, b.ar, 0x15) || memcmp(a.dac, b.dac, 768) || a.latch != b.latch;
		}
	}
	printf("%d rounds, %ld accesses (%ld directly), %ld pictures (%ld flat), entered %ld, left %ld; differ: reads %ld, memory %ld, pictures %ld, registers %ld\nleft at", rounds, acc, direct, pics, flatpics, enters, leaves, badr, badv, badp, badreg);
	static const char *nm[] = { "SR", "GR", "CR", "3" };
	for (int i = 0; i < 4; i++) for (int k = 0; k < 256; k++) if (by[i][k]) printf(" %s%02X:%ld", nm[i], k, by[i][k]);
	puts("");
	return badr || badv || badp || badreg;
}
