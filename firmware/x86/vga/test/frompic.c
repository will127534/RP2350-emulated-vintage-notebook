/* frompic <in.ppm> <out.pgm> [opt] : an 800 x 600 picture of at most 16 colours through vnbvga (mode 6Ah's registers, DAC, planar writes,
 * all by ports and guest accesses), and the panel's picture of it. To compare with x86/ref/onebit.py's. */
#include <stdio.h>
#include <stdlib.h>
#include "../vnbvga.h"
static vnbvga_t v; static uint32_t vr[65536]; static uint8_t px[1440000], bits[60000];
static void w(int p, int i, int x) { vnbvga_out(&v, p, i); vnbvga_out(&v, p + 1, x); }
int main(int c, char **a)
{
	FILE *f = fopen(a[1], "rb"); int W, H, n = 0; uint32_t pal[16];
	if (!f || fscanf(f, "P6 %d %d 255", &W, &H) != 2 || W != 800 || H != 600) return 1;
	fgetc(f); if (fread(px, 1, sizeof px, f) != sizeof px) return 1;
	vnbvga_init(&v, (uint8_t *)vr, sizeof vr);
	vnbvga_out(&v, 0x3c2, 0x67);
	w(0x3d4, 0x11, 0); w(0x3d4, 1, 99); w(0x3d4, 7, 0x42 | 0x10); w(0x3d4, 0x12, 599 & 255); w(0x3d4, 9, 0x40); w(0x3d4, 0x13, 50); w(0x3d4, 0x17, 0xe3); w(0x3d4, 0x18, 255);
	w(0x3c4, 2, 15); w(0x3c4, 4, 6); w(0x3ce, 5, 2); w(0x3ce, 6, 5); w(0x3ce, 8, 255);
	vnbvga_in(&v, 0x3da);
	for (int i = 0; i < 16; i++) { vnbvga_out(&v, 0x3c0, i); vnbvga_out(&v, 0x3c0, i); }
	vnbvga_out(&v, 0x3c0, 0x30); vnbvga_out(&v, 0x3c0, 1);
	for (int i = 0; i < 480000; i++) {
		uint32_t k = px[3 * i] << 16 | px[3 * i + 1] << 8 | px[3 * i + 2]; int j = 0;
		while (j < n && pal[j] != k) j++;
		if (j == n) { if (n == 16) { puts("more than 16 colours"); return 1; } pal[n++] = k; vnbvga_out(&v, 0x3c8, j); for (int s = 16; s >= 0; s -= 8) vnbvga_out(&v, 0x3c9, (k >> s & 255) >> 2); }
		vnbvga_out(&v, 0x3cf, 0x80 >> (i & 7)); vnbvga_mem_read(&v, 0xa0000 + i / 8); vnbvga_mem_write(&v, 0xa0000 + i / 8, j);
	}
	if (c > 3) v.opt = atoi(a[3]);
	vnbvga_render_1bpp(&v, bits, 800, 600, 100);
	f = fopen(a[2], "wb"); fprintf(f, "P5\n800 600\n255\n");
	for (int i = 0; i < 480000; i++) putc(bits[i / 8] >> (7 - (i & 7)) & 1 ? 255 : 0, f);
	return fclose(f);
}
