/* greypic.c: vnbgrey.inc on states of the VGA that pcbench left (VNB_STATE, see video_vnb.c).
 *   greypic <state> <out.pgm> [name=value ...]	the panel's picture, each dot 0..3, upright; turns= pictures drawn first (the gain settles), flip=1,
 *						dither= bend= gain= l1= l2= (levels, 0..255)
 *   greypic check <state ...>			random writes, drawn from the change flags against drawn from nothing; both ways round
 * gcc -O2 -w -fno-strict-aliasing -DVNB_GREY -o greypic greypic.c ../vnbvga.c ../vnbrender.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../vnbgrey.h"
uint32_t vnbgrey_work[VNBGREY_WORK / 4];
static vnbvga_t v; static uint32_t vr[65536]; static uint8_t a[60000], b[60000], a2[60000], b2[60000];
static int load(const char *n)
{
	FILE *f = fopen(n, "rb");
	if (!f) return 0;
	vnbvga_init(&v, (uint8_t *)vr, sizeof vr);
	fread(v.sr, 1, sizeof v.sr + sizeof v.gr + sizeof v.cr + sizeof v.ar, f); v.ar_index = getc(f); v.dac_mask = getc(f);
	fread(v.dac, 1, 768, f); fread(v.vbe, 2, 11, f); fread(&v.vbe_start, 4, 1, f); fread(vr, 1, sizeof vr, f); fclose(f);
	v.pal_touched = 1;
	return 1;
}
static int dot(int x, int y, int flip)
{
	int l = flip ? 799 - x : x, p = flip ? y : 599 - y;
	return (l < 400 ? a : b)[l % 400 * 150 + p / 4] >> (6 - 2 * (p & 3)) & 3;
}
int main(int c, char **arg)
{
	int turns = 200, flip = 0, bad = 0;
	if (!strcmp(arg[1], "check")) {
		for (int k = 2; k < c; k++) {
			unsigned long n = 0, one = 0;
			if (!load(arg[k])) return 1;
			vnbgrey_render(&v, a, b, 0, 1);
			printf("%s: %ux%u, wants %d", arg[k], vnbgrey.w, vnbgrey.h, vnbgrey_wants(&v));
			vnbgrey.gain_set = 22; vnbgrey.touched = 1;
			for (int r = 0; r < 300; r++) {
				int f = r / 100 & 1;
				uint32_t at = rand() % 65536, len = rand() % 300;
				for (uint32_t i = at; i < at + len; i++) { vr[i & 65535] = rand() * 2654435761u; v.dirty[(i & 65535) >> 6] = 1; }
				if (r % 50 == 7) { v.dac[rand() % 768] = rand() & 63; v.pal_touched = 1; }
				if (r % 60 == 9) v.cr[13] = rand();
				if (r % 70 == 9) v.ar[0x13] = rand() & 7;
				uint32_t s = vnbgrey.bands;
				vnbgrey_render(&v, a, b, f, 0);
				one += vnbgrey.bands - s; n++;
				memcpy(a2, a, 60000); memcpy(b2, b, 60000);
				memset(a, 0x55, 60000); memset(b, 0x55, 60000);
				vnbgrey_render(&v, a, b, f, 1);
				if (memcmp(a, a2, 60000) || memcmp(b, b2, 60000)) {
					int y0 = 999, y1 = -1, x0 = 999, x1 = -1;
					for (int i = 0; i < 120000; i++) if ((i < 60000 ? a[i] : b[i - 60000]) != (i < 60000 ? a2[i] : b2[i - 60000])) { int y = i % 150, x = i / 150; if (y < y0) y0 = y; if (y > y1) y1 = y; if (x < x0) x0 = x; if (x > x1) x1 = x; }
					printf("\n round %d: gate lines %d-%d, bytes %d-%d; written %x+%u, start %x, pan %u", r, x0, x1, y0, y1, at, len, v.cr[12] << 8 | v.cr[13], v.ar[0x13]);
					bad++;
				}
			}
			vnbgrey.gain_set = 0;
			printf(", %lu pictures, %.1f strips each, different: %d\n", n, (double)one / n, bad);
		}
		return bad != 0;
	}
	if (!load(arg[1])) return 1;
	for (int i = 3; i < c; i++) {
		char *e = strchr(arg[i], '='); int x = atoi(e + 1);
		if (*arg[i] == 't') turns = x; else if (*arg[i] == 'f') flip = x; else if (*arg[i] == 'd') vnbgrey.dither = x; else if (*arg[i] == 'b') vnbgrey.bend = x;
		else if (*arg[i] == 'g') vnbgrey.gain_set = x; else vnbgrey.level[arg[i][1] - '0'] = x;
	}
	for (int i = 0; i < turns; i++) vnbgrey_render(&v, a, b, flip, !i);
	printf("%s: %ux%u wants %d, gain %u/16, bright end %u, %u pictures, %u tables\n", arg[1], vnbgrey.w, vnbgrey.h, vnbgrey_wants(&v), vnbgrey.gain, vnbgrey.bright, vnbgrey.pictures, vnbgrey.palettes);
	FILE *f = fopen(arg[2], "wb"); fprintf(f, "P5\n800 600\n255\n");
	for (int y = 0; y < 600; y++) for (int x = 0; x < 800; x++) putc(dot(x, y, flip), f);
	return fclose(f);
}
