/* m33cost.c : M33 instructions the AdLib costs for each sample the player gets; built and run by m33cost.sh. Arguments: traces of FM_TRACE */
#include "../../cpu/bare.h"
#include "../opl2.c"
#include "../adlib.c"
machine M;
static uint64_t clk_us;
static uint64_t now_fn(void) { return clk_us; }
static int32_t b[256];
static u32 most;
static uint64_t block(void)
{
	uint64_t a[2], z[2];
	for (int i = 0; i < 256; i++) b[i] = 0;
	counters(a); adlib_mix(b, 256, (u32)clk_us); counters(z);
	clk_us += 11531;
	u32 n = z[1] - a[1]; if (n > most) most = n;
	return n;
}
static void w(int r, int v) { adlib_write(0x388, r); adlib_write(0x389, v); }
static void run_(const char *n)
{
	uint64_t s = 0; most = 0;
	for (int i = 0; i < 80; i++) s += block();
	printf("%-52s %5u instructions a sample (most in a block of 256: %u), %d channels\n", n, (u32)(s / (80 * 256)), most / 256, opl_voices());
}
static void note(int c, int wave, int am)
{
	for (int i = 0; i < 2; i++) { int s = slot[c] + 3 * i; w(0x20 + s, 0x21 + (am ? 0xc0 : 0) + i); w(0x40 + s, 10); w(0x60 + s, 0xf1); w(0x80 + s, 0x13); w(0xe0 + s, wave); }
	w(0xc0 + c, 6 | am); w(0xa0 + c, 0x44 + 9 * c); w(0xb0 + c, 0x20 | 4 << 2 | 1);
}
int main(int argc, char **argv)
{
	M.cfg.now_us = now_fn; clk_us = 1000000;
	counters_start(); adlib_reset(); adlib_init(22200300);
	block();
	run_("silence");
	w(1, 0x20); note(0, 0, 0); run_("one note, sines, feedback");
	for (int c = 1; c < 9; c++) note(c, 0, 0);
	run_("nine notes, sines, feedback");
	for (int c = 0; c < 9; c++) note(c, 1 + c % 3, 1);
	run_("nine notes, other wave forms, tremolo and vibrato");
	for (int c = 6; c < 9; c++) w(0xb0 + c, 0x11);
	for (int i = 0; i < 20; i++) block();
	w(0xbd, 0x3f); run_("six notes and the five drums");
	for (int c = 0; c < 9; c++) w(0xb0 + c, 0);
	w(0xbd, 0); for (int i = 0; i < 3000; i++) block();
	run_("all released");
	printf("RAM: chip %u, wave table %u, registers and mixer %u, queue %u, counters %u bytes\n", (u32)(sizeof Y + sizeof opl_reg), (u32)sizeof wave, (u32)(sizeof P + sizeof C), (u32)sizeof Q, (u32)sizeof adlib_stat);
	for (int k = 1; k < argc; k++) {
		int fd = sys(5, (long)argv[k], 0, 0, 0, 0, 0), len = sys(19, fd, 0, 2, 0, 0, 0) / 8, i = 0, hist[8] = { 0 };
		const u32 (*t)[2] = map(len * 8, fd);
		adlib_reset(); adlib_init(22200300); most = 0;
		uint64_t s = 0, wr = 0; u32 n = 0; clk_us = t[0][0];
		while (i < len) {
			uint64_t keep = clk_us;
			while (i < len && (int32_t)(t[i][0] - (u32)(keep + 11531)) < 0) { clk_us = t[i][0]; send(t[i][1] >> 8, t[i][1]); i++; }
			clk_us = keep; u32 c = block(); s += c; n++; c /= 256 * 100; hist[c > 7 ? 7 : c]++;
		}
		printf("%s: %u s, %u writes: %u instructions a sample in the mean, %u in the dearest block; blocks by hundreds:", argv[k], n * 256 / 22200, len, (u32)(s / n / 256), most / 256);
		for (int j = 0; j < 8; j++) printf(" %d", hist[j]);
		printf("\n");
	}
	return 0;
}
