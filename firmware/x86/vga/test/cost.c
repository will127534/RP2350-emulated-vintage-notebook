/* cost <log> : what each stretch between two frame marks cost: accesses the guest made, our time for them, and for bringing the panel's
 * picture up to date at every tick (60 a second of the recorder's time), the lines drawn and the full redraws. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "refglue.h"
#include "../vnbvga.h"
uint32_t get_uticks() { return 0; }
void *pci_register_device() { return 0; }
void pci_register_bar() {}
static uint32_t now;
static uint32_t clk(void *a) { (void)a; return now; }
static double sec(void) { struct timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static vnbvga_t v; static uint32_t vr[65536]; static uint8_t bits[60000], fresh[60000];
#define U24(p) ((p)[0] | (p)[1] << 8 | (p)[2] << 16)
#define PASSES 5
typedef struct { char nm[17]; long w, bytes, r, io, ticks, draws, lines, full; double acc, draw; } seg_t;
static seg_t S[200];
int main(int c, char **a)
{
	FILE *f = fopen(a[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
	uint8_t *log = malloc(n + 8), *e = log + n; if (fread(log, 1, n, f) != (size_t)n) return 1;
	int opt = c > 2 ? atoi(a[2]) : 0, k = 0;
	for (int pass = 0; pass < PASSES; pass++) {
		snap_t t; uint8_t *p = log + 1;
		memcpy(&t, p, sizeof t); p += sizeof t;
		vnbvga_init(&v, (uint8_t *)vr, sizeof vr); vnbvga_set_clock(&v, clk, 0); v.opt = opt; now = 0;
		memcpy(vr, p, 0x40000); p += 0x40000;		/* logs from power-on: the registers are those of init */
		k = 0;
		seg_t z = { { 0 } };
		double t0 = sec();
		while (p < e) {
			switch (*p++) {
			case L_OUT: z.io++; vnbvga_out(&v, 0x3b0 + p[0], p[1]); p += 2; break;
			case L_IN: z.io++; vnbvga_in(&v, 0x3b0 + p[0]); p += 2; break;
			case L_W8: z.w++; z.bytes++; vnbvga_mem_write(&v, 0xa0000 + U24(p), p[3]); p += 4; break;
			case L_W16: z.w++; z.bytes += 2; vnbvga_mem_write16(&v, 0xa0000 + U24(p), p[3] | p[4] << 8); p += 5; break;
			case L_W32: { uint32_t x; memcpy(&x, p + 3, 4); z.w++; z.bytes += 4; vnbvga_mem_write32(&v, 0xa0000 + U24(p), x); p += 7; break; }
			case L_WS: { int l = p[3] | p[4] << 8; z.w++; z.bytes += l; vnbvga_mem_write_run(&v, 0xa0000 + U24(p), p + 5, l); p += 5 + l; break; }
			case L_R8: z.r++; vnbvga_mem_read(&v, 0xa0000 + U24(p)); p += 4; break;
			case L_VOUT: vnbvga_vbe_out(&v, 0x1ce + p[0], p[1] | p[2] << 8); p += 3; break;
			case L_VIN: p += 3; break;
			case L_TICK: {
				double t1 = sec();
				now += 16667; z.ticks++; z.acc += t1 - t0;
				if (vnbvga_render_1bpp(&v, bits, 800, 600, 100)) { z.draws++; int l = v.changed_y1 - v.changed_y0 + 1; z.lines += l; z.full += l >= 480; }
				t0 = sec(); z.draw += t0 - t1;
				break;
			}
			case L_FRAME: {
				z.acc += sec() - t0;
				memcpy(z.nm, p + 10, 16); p += 26;
				if (pass && S[k].acc < z.acc) z.acc = S[k].acc;
				if (pass && S[k].draw < z.draw) z.draw = S[k].draw;
				S[k++] = z; memset(&z, 0, sizeof z);
				t0 = sec();
				break;
			}
			default: puts("bad log"); return 1;
			}
		}
	}
	(void)fresh;
	printf("%-14s %8s %8s %8s %7s %8s | %5s %5s %6s %4s %8s\n", "", "writes", "bytes", "reads", "ports", "ours us", "ticks", "drawn", "lines", "full", "us");
	for (int i = 0; i < k; i++) printf("%-14s %8ld %8ld %8ld %7ld %8.0f | %5ld %5ld %6ld %4ld %8.0f\n", S[i].nm, S[i].w, S[i].bytes, S[i].r, S[i].io, S[i].acc * 1e6, S[i].ticks, S[i].draws, S[i].lines, S[i].full, S[i].draw * 1e6);
	return 0;
}
