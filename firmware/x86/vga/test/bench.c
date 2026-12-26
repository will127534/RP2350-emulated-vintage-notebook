/* bench: millions of guest writes a second (one core of the Pi), the reference's vga_mem_write against ours, for the mixes a
 * planar driver uses; and the time of a full 1-bit picture. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "refglue.h"
#include "../vnbvga.h"
uint32_t get_uticks() { return 0; }
void *pci_register_device() { return 0; }
void pci_register_bar() {}
static double sec(void) { struct timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static vnbvga_t v;
static uint32_t fb[800 * 600], vr[0x10000];
static uint8_t rv[0x40000], bits[60000], src[65536];
static VGAState *s;
static void out(int p, int x) { vga_ioport_write(s, p, x); vnbvga_out(&v, p, x); }
static void regs(int sr2, int gr0, int gr1, int gr3, int gr5, int gr8)
{
	int g[9] = { gr0, gr1, 0, gr3, 0, gr5, 5, 15, gr8 };
	out(0x3c4, 2); out(0x3c5, sr2); out(0x3c4, 4); out(0x3c5, 6);
	for (int i = 0; i < 9; i++) { out(0x3ce, i); out(0x3cf, g[i]); }
}
#define N 20000000
#define RUN(name, ref, ours) do { \
	double b[2] = { 9, 9 }; \
	for (int k = 0; k < 3; k++) { double t0 = sec(); for (uint32_t i = 0; i < N; i++) { uint32_t a = (i * 81) & 0x7fff; ref; } double t1 = sec(); \
		for (uint32_t i = 0; i < N; i++) { uint32_t a = (i * 81) & 0x7fff; ours; } double t2 = sec(); \
		if (t1 - t0 < b[0]) b[0] = t1 - t0; if (t2 - t1 < b[1]) b[1] = t2 - t1; } \
	printf("%-58s %7.0f %7.0f  x%.1f\n", name, N / b[0] / 1e6, N / b[1] / 1e6, b[0] / b[1]); } while (0)
int main(void)
{
	s = vga_init((char *)rv, sizeof rv, (uint8_t *)fb, 800, 600);
	vnbvga_init(&v, (uint8_t *)vr, sizeof vr);
	for (int i = 0; i < 65536; i++) src[i] = rand();
	printf("%-58s %7s %7s\n", "million a second", "ref", "ours");
	regs(15, 0, 0, 0, 0, 255);
	RUN("mode 0, plain byte", vga_mem_write(s, a, i), vnbvga_mem_write(&v, 0xa0000 + a, i));
	regs(15, 5, 15, 0, 0, 255);
	RUN("mode 0, set/reset (solid fill)", vga_mem_write(s, a, i), vnbvga_mem_write(&v, 0xa0000 + a, i));
	regs(4, 0, 0, 0, 0, 255);
	RUN("mode 0, one plane by the map mask", vga_mem_write(s, a, i), vnbvga_mem_write(&v, 0xa0000 + a, i));
	regs(15, 5, 15, 0x18, 0, 0x3c);
	RUN("mode 0, set/reset, xor, bit mask, read then write", (vga_mem_read(s, a), vga_mem_write(s, a, i)), (vnbvga_mem_read(&v, 0xa0000 + a), vnbvga_mem_write(&v, 0xa0000 + a, i)));
	RUN("the same with OUT 3CFh (bit mask) before each", (vga_ioport_write(s, 0x3cf, i & 255), vga_mem_read(s, a), vga_mem_write(s, a, i)), (vnbvga_out(&v, 0x3cf, i), vnbvga_mem_read(&v, 0xa0000 + a), vnbvga_mem_write(&v, 0xa0000 + a, i)));
	regs(15, 5, 0, 0, 3, 255);
	RUN("mode 3 (text), read then write", (vga_mem_read(s, a), vga_mem_write(s, a, i)), (vnbvga_mem_read(&v, 0xa0000 + a), vnbvga_mem_write(&v, 0xa0000 + a, i)));
	regs(15, 0, 0, 0, 2, 0xf0);
	RUN("mode 2, read then write", (vga_mem_read(s, a), vga_mem_write(s, a, i)), (vnbvga_mem_read(&v, 0xa0000 + a), vnbvga_mem_write(&v, 0xa0000 + a, i)));
	regs(15, 0, 0, 0, 1, 255);
	RUN("mode 1 copy, read then write", (vga_mem_read(s, a), vga_mem_write(s, a + 80, i)), (vnbvga_mem_read(&v, 0xa0000 + a), vnbvga_mem_write(&v, 0xa0050 + a, i)));
	/* runs of 80 */
	{
		double t[7]; int k = 200000; uint8_t x = 0;
		t[0] = sec(); for (int i = 0; i < k; i++) for (int j = 0; j < 80; j++) { x = vga_mem_read(s, i % 400 * 80 + j + 80); vga_mem_write(s, i % 400 * 80 + j, x); }
		t[1] = sec(); for (int i = 0; i < k; i++) vnbvga_mem_copy(&v, 0xa0000 + i % 400 * 80, 0xa0050 + i % 400 * 80, 1, 80, 0);
		t[2] = sec();
		printf("%-58s %7.0f %7.0f  x%.1f\n", "mode 1 copy, runs of 80 (REP MOVSB)", k * 80 / (t[1] - t[0]) / 1e6, k * 80 / (t[2] - t[1]) / 1e6, (t[1] - t[0]) / (t[2] - t[1]));
		regs(15, 5, 15, 0, 0, 255);
		t[0] = sec(); for (int i = 0; i < k; i++) for (int j = 0; j < 80; j++) vga_mem_write(s, i % 400 * 80 + j, 255);
		t[1] = sec(); for (int i = 0; i < k; i++) vnbvga_mem_fill(&v, 0xa0000 + i % 400 * 80, 255, 1, 80);
		t[2] = sec();
		printf("%-58s %7.0f %7.0f  x%.1f\n", "solid fill, runs of 80 (REP STOSB)", k * 80 / (t[1] - t[0]) / 1e6, k * 80 / (t[2] - t[1]) / 1e6, (t[1] - t[0]) / (t[2] - t[1]));
		regs(1, 0, 0, 0, 0, 255);
		t[0] = sec(); for (int i = 0; i < k; i++) for (int j = 0; j < 80; j++) vga_mem_write(s, i % 400 * 80 + j, src[j]);
		t[1] = sec(); for (int i = 0; i < k; i++) vnbvga_mem_write_run(&v, 0xa0000 + i % 400 * 80, src, 80);
		t[2] = sec();
		printf("%-58s %7.0f %7.0f  x%.1f\n", "one plane from memory, runs of 80 (REP MOVSB)", k * 80 / (t[1] - t[0]) / 1e6, k * 80 / (t[2] - t[1]) / 1e6, (t[1] - t[0]) / (t[2] - t[1]));
	}
	/* pictures: 640 x 480 */
	out(0x3c2, 0x67); out(0x3d4, 0x11); out(0x3d5, 0x0c); out(0x3d4, 7); out(0x3d5, 0x3e); out(0x3d4, 9); out(0x3d5, 0x40); out(0x3d4, 0x12); out(0x3d5, 0xdf); out(0x3d4, 0x17); out(0x3d5, 0xe3); out(0x3d4, 0x18); out(0x3d5, 0xff);
	vnbvga_in(&v, 0x3da); out(0x3c0, 0x30); out(0x3c0, 1);
	regs(15, 0, 0, 0, 0, 255);
	for (int c = 0; c < 8; c++) {
		static const char *nm[8] = { "16 colours, noise", "16 colours, flat areas with lines", "two colours (AR12 = 1)", "two colours, enlarged 5:4",
			"800 x 600, 16 colours, noise", "800 x 600, 16 colours, flat areas", "800 x 600, dithered, noise", "800 x 600, dithered, flat areas" };
		if (c == 2) { vnbvga_in(&v, 0x3da); out(0x3c0, 0x32); out(0x3c0, 1); vnbvga_in(&v, 0x3da); out(0x3c0, 0x21); out(0x3c0, 63); }
		if (c == 3) v.opt = VNB_ENLARGE;
		if (c == 4) {	/* mode 6Ah's size */
			vnbvga_in(&v, 0x3da); out(0x3c0, 0x32); out(0x3c0, 15); vnbvga_in(&v, 0x3da); out(0x3c0, 0x21); out(0x3c0, 1);
			out(0x3d4, 1); out(0x3d5, 99); out(0x3d4, 7); out(0x3d5, 0x72); out(0x3d4, 0x12); out(0x3d5, 0x57); out(0x3d4, 0x13); out(0x3d5, 50); v.opt = 0;
		}
		if (c == 6) v.opt = VNB_DITHER;
		for (int i = 0; i < 0x10000; i++) vr[i] = (c == 1 || c == 5 || c == 7) ? (i / 80 % 20 && i % 9 ? 0x00ffffff : 0) : (uint32_t)rand() * 2 + rand();
		double t0 = sec(); for (int i = 0; i < 300; i++) { v.force = 1; vnbvga_render_1bpp(&v, bits, 800, 600, 100); }
		double t1 = sec(); for (int i = 0; i < 300; i++) vnbvga_render_1bpp(&v, bits, 800, 600, 100);
		double t2 = sec();
		printf("full picture, %-34s %6.0f us; nothing changed %5.1f us\n", nm[c], (t1 - t0) / 300 * 1e6, (t2 - t1) / 300 * 1e6);
	}
	printf("state: %d bytes\n", (int)sizeof v);
	return 0;
}
