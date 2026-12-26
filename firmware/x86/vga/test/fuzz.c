/* fuzz [seed] [rounds]: the same pseudo-random port writes and memory accesses into the reference's VGA and vnbvga, starting from
 * the registers of every BIOS mode in modes.vlog; then compares what was read, video memory, latch and the colour
 * picture. Runs (fill, copy, write_run, read_run) are compared with the reference doing one byte (element) after another. */
#include <stdlib.h>
#include <string.h>
#include "refglue.h"
#include "../vnbvga.h"
#define W 800
#define H 600
uint32_t get_uticks() { return 0; }
void *pci_register_device() { return 0; }
void pci_register_bar() {}
static uint32_t rs = 1;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static vnbvga_t v, v2;
static uint32_t fb[W * H], mine[W * H], vr[0x10000];
static uint8_t rv[0x40000], bits[60000], fresh[60000];
static VGAState *s;
static void out(int p, int x) { vga_ioport_write(s, p, x); vnbvga_out(&v, p, x); }
/* The 128 KB window (GR6 map 0) without odd/even addressing: a VGA has 16 address lines to its memory, so its second half shows
 * the first again, and vnbvga does that. The reference is no VGA there: in chain-4 it goes on into VGA addresses 4000h-7FFFh, which
 * chain-4 cannot reach on 256 KB, and in planar mode nothing answers. So the reference is asked at the address a VGA would use. */
static uint32_t vga_addr(uint32_t a) { return a - 0xa0000 < 0x20000 && v.mirror ? 0xa0000 + (a & 0xffff) : a; }
static uint8_t rd(uint32_t a) { a = vga_addr(a); return a - 0xa0000 < 0x20000 ? vga_mem_read(s, a - 0xa0000) : 0xff; }
static void wr(uint32_t a, uint8_t x) { a = vga_addr(a); if (a - 0xa0000 < 0x20000) vga_mem_write(s, a - 0xa0000, x); }

int main(int argc, char **argv)
{
	rs = argc > 1 ? atoi(argv[1]) * 2654435761u | 1 : 1;
	int rounds = argc > 2 ? atoi(argv[2]) : 20000;
	static const uint8_t modes[][3] = { { 0x00, 0x0e, 2 }, { 0x00, 5, 6 }, { 0x40, 5, 14 }, { 0x30, 0x0f, 2 }, { 0x10, 0x0e, 2 } };	/* GR5, GR6, SR4 */
	long acc = 0, badr = 0, badv = 0, badp = 0, bad1 = 0, pics = 0, badpics = 0, skipped = 0;
	s = vga_init((char *)rv, sizeof rv, (uint8_t *)fb, W, H);
	vnbvga_init(&v, (uint8_t *)vr, sizeof vr);
	memcpy(vr, rv, sizeof vr);
	for (int r = 0; r < rounds; r++) {
		int m = rnd() % 5;
		if (rnd() % 8 == 0) {
			out(0x3ce, 5); out(0x3cf, modes[m][0] | (rnd() & 0xb)); out(0x3ce, 6); out(0x3cf, rnd() % 4 ? modes[m][1] : rnd());
			out(0x3c4, 4); out(0x3c5, modes[m][2]);
		}
		for (int i = rnd() % 6; i--; ) switch (rnd() % 12) {
		case 0: case 1: case 2: { static const uint8_t g[] = { 0, 1, 2, 3, 4, 5, 7, 8, 8 }; int k = g[rnd() % 9]; out(0x3ce, k); out(0x3cf, k == 5 ? (v.gr[5] & ~11) | (rnd() & 11) : rnd()); break; }
		case 3: case 4: out(0x3c4, 2); out(0x3c5, rnd() % 3 ? 15 : rnd()); break;
		case 5: { static const uint8_t k[] = { 8, 9, 10, 11, 12, 13, 14, 15, 0x13, 0x14, 0x17, 0x18, 7, 1, 0x12 }; int n = k[rnd() % 15], x = rnd();
			if (n == 1) x = rnd() & 1 ? 79 : 39; if (n == 0x12) x = 0x8f; if (n == 9) x = (x & 0xdf) | (rnd() & 1 ? 0 : 15); if (n == 7) x = 0x1f; if (n == 0x13) x = x & 1 ? 40 : 20;
			if (n == 0x17) x |= 0xa0; if (n == 0x0c) x &= rnd() % 4 ? 0x3f : 0xff;
			out(0x3d4, 0x11); out(0x3d5, 0x0e); out(0x3d4, n); out(0x3d5, x); break; }
		case 6: vga_ioport_read(s, 0x3da); vnbvga_in(&v, 0x3da); { int k = rnd() % 0x15; out(0x3c0, k | 0x20); out(0x3c0, k == 0x12 ? (rnd() & 1 ? 1 : 15) : k == 0x10 ? (rnd() & 0xee) | (v.gr[6] & 1) : rnd() & 63); } break;
		case 7: out(0x3c8, rnd()); for (int j = 0; j < 9; j++) out(0x3c9, rnd() & 63); break;
		case 8: out(0x3c4, 1); out(0x3c5, rnd() & 9); out(0x3c4, 3); out(0x3c5, rnd()); break;
		case 9: out(0x3c6, rnd() % 4 ? 0xff : rnd()); break;
		case 10: if (rnd() % 20 == 0) out(0x3c2, 0x65 | (rnd() & 2)); else out(0x3c2, 0x67); break;
		case 11: { static const uint16_t p[] = { 0x3c0, 0x3c1, 0x3c4, 0x3c5, 0x3c6, 0x3c7, 0x3c8, 0x3c9, 0x3ca, 0x3cc, 0x3ce, 0x3cf, 0x3d4, 0x3d5, 0x3b4, 0x3b5 }; int q = p[rnd() % 16];
			if ((vga_ioport_read(s, q) & 255) != vnbvga_in(&v, q)) { if (badr++ < 5) printf("port %x\n", q); } break; }
		}
		for (int i = rnd() % 20; i--; acc++) {
			uint32_t a = 0xa0000 + (rnd() & 0x1ffff), b, x = rnd(), n = rnd() % (rnd() % 8 ? 200 : 9000);
			uint8_t buf[9000], buf2[9000];
			if (v.win_size) a = v.win_start + rnd() % v.win_size;
			if (v.mirror && rnd() % 4 == 0) a += 0x10000;		/* the second half of the 128 KB window */
			switch (rnd() % 14) {
			case 0: case 1: case 2: wr(a, x); vnbvga_mem_write(&v, a, x); break;
			case 3: wr(a, x); wr(a + 1, x >> 8); vnbvga_mem_write16(&v, a, x); break;
			case 4: for (int j = 0; j < 4; j++) wr(a + j, x >> 8 * j); vnbvga_mem_write32(&v, a, x); break;
			case 5: case 6: case 7: if (rd(a) != vnbvga_mem_read(&v, a)) badr++; break;
			case 8: { uint32_t q = 0; for (int j = 0; j < 4; j++) q |= (uint32_t)rd(a + j) << 8 * j; if (q != vnbvga_mem_read32(&v, a)) badr++; break; }
			case 9: case 10: { int u = 1 << rnd() % 3; if (rnd() & 1) x = (x & 255) * 0x01010101u; vnbvga_mem_fill(&v, a, x, u, n / u); for (uint32_t j = 0; j < n / u * u; j++) wr(a + j, x >> 8 * (j % u)); break; }
			case 11: for (uint32_t j = 0; j < n; j++) buf[j] = rnd(); vnbvga_mem_write_run(&v, a, buf, n); for (uint32_t j = 0; j < n; j++) wr(a + j, buf[j]); break;
			case 12: vnbvga_mem_read_run(&v, a, buf, n); for (uint32_t j = 0; j < n; j++) buf2[j] = rd(a + j); if (memcmp(buf, buf2, n)) badr++; break;
			case 13: { int u = rnd() & 1 ? 1 : 1 << rnd() % 3, d = rnd() & 1; b = rnd() & 1 ? a + rnd() % 200 - 100 : v.win_start + rnd() % (v.win_size | 1) + (v.mirror && rnd() % 4 == 0 ? 0x10000 : 0);
				if (rnd() & 1) { out(0x3ce, 5); out(0x3cf, (v.gr[5] & ~3) | 1); }
				vnbvga_mem_copy(&v, a, b, u, n / u, d);
				for (uint32_t j = 0; j < n / u; j++) { uint32_t da = d ? a - j * u : a + j * u, sa = d ? b - j * u : b + j * u; uint8_t t[4]; for (int k = 0; k < u; k++) t[k] = rd(sa + k); for (int k = 0; k < u; k++) wr(da + k, t[k]); }
				break; }
			}
		}
		if (r % 4 == 0) {
			static const int opts[] = { 0, 0, 1, 2, 256, 260, 16, 64, 192, 32, 256, 264 };
			if (rnd() % 16 == 0) v.opt = opts[rnd() % 12];
			v.hold_cursor = rnd() & 1; v.hold_blink = rnd() & 1;
			snap_t t; ref_get(s, &t);
			if (t.latch != v.latch) badr++;
			if (memcmp(rv, vr, sizeof rv)) { badv++; memcpy(vr, rv, sizeof rv); v.force = 1; }
			pics++;
			ref_frame(s, v.hold_cursor, v.hold_blink);
			vnbvga_render_rgb(&v, mine, W, H, W * 4);
			long b = 0; for (int i = 0; i < W * H; i++) b += ((fb[i] ^ mine[i]) & 0xffffff) != 0;
			if (!(v.gr[6] & 1) && 0x18f / ((v.cr[9] & 31) + 1) > 62) b = 0, skipped++;	/* the reference draws no text of more than 64 rows */
			badp += b;
			if (b && badpics++ < 8) printf("round %d: %ld pixels; gr5 %02x gr6 %02x sr1 %02x cr1 %02x cr8 %02x cr9 %02x cr17 %02x cr18 %02x cr7 %02x cr13 %02x ar10 %02x ar13 %02x start %02x%02x\n", r, b, v.gr[5], v.gr[6], v.sr[1], v.cr[1], v.cr[8], v.cr[9], v.cr[0x17], v.cr[0x18], v.cr[7], v.cr[0x13], v.ar[0x10], v.ar[0x13], v.cr[12], v.cr[13]);
			vnbvga_render_1bpp(&v, bits, W, H, 100);
			v2 = v; v2.force = 1; vnbvga_render_1bpp(&v2, fresh, W, H, 100);
			if (memcmp(bits, fresh, sizeof bits)) { if (bad1++ < 5) printf("round %d: 1-bit picture not up to date, opt %d gr5 %02x gr6 %02x two %d\n", r, v.opt, v.gr[5], v.gr[6], v.two); for (int i = 0, k = 0; i < 60000 && k < 6; i++) if (bits[i] != fresh[i]) { k++; printf("  line %d byte %d: %02x, should be %02x\n", i / 100, i % 100, bits[i], fresh[i]); } v.force = 1; }
		}
	}
	printf("%d rounds, %ld memory operations: %ld wrong reads, %ld times video memory differed; %ld pictures, %ld with %ld pixels different; 1-bit picture stale %ld times; %ld pictures not compared\n", rounds, acc, badr, badv, pics, badpics, badp, bad1, skipped);
	return badr || badv || badp || bad1;
}
