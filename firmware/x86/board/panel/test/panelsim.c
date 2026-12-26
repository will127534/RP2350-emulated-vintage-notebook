/* panelsim.c: the panel driver with the grey levels (video_ls060.c, grey_panel.inc, panel.c as they are) and the renderers, on a panel made from the
 * data sheet and what was measured on the notebook: OVSYNC every 32.48 ms, a copy of the memory to the glass of 23.5 ms.
 *   panelsim <copy begins, us after the pulse> <us a picture takes to make> <fast 0|1> <keep 0|1> <out folder> <text state> <grey state ...>
 * keep: 1-bit loads leave the memory's lower three bits as they were (the data sheet does not say).
 * Every copy to the glass is compared with the memory as it was after each of the last loads: anything else is a torn or half-made picture. */
#include <stdio.h>
#include <stdlib.h>
#include "../video_ls060.c"
#include "../panel.c"
#undef vnbgrey_render

sio_t sim_sio; iob_t sim_iob; pio_t sim_pio; const int lcd_ls060_write_program = 0;
uint8_t frame[60000] __attribute__((aligned(4)));
void power_monitor_init(void) { } void power_monitor_poll(void) { } uint32_t power_monitor_cell_shown(int n) { return 0; }

static uint64_t now_ns, pulse_ns; static uint32_t t_copy, keep;
static uint8_t ram[800][600], glass[800][600], after[3][800][600];
static struct { int cs, rs, wr, data, cmd, npar, par[8], bits, fload, dither, movie, x, y, x0, y0, w, h, line, copying, pulse, irq; uint64_t copy_ns, next_ns; double byte_ns; } S = { .cs = 1, .wr = 1, .bits = 2 };
static void (*irq)(void);
static const uint8_t *src; static uint32_t left_b; static double due;
static uint32_t n_load, n_copy, n_torn, n_cmd, n_early, n_fast, n_over;

static void end_load(void) { memmove(after[1], after[0], 2 * sizeof ram); memcpy(after[0], ram, sizeof ram); n_load++; }
static void latch(int d)
{
	if (!S.rs) {
		if (S.copying && d != 0x20 && d != 0x22 && d != 0x33) { n_early++; fprintf(stderr, "command %02x during a copy\n", d); }
		S.cmd = d; S.npar = 0; n_cmd++;
		if (d == 0x20) { S.x0 = S.y0 = 0; S.w = 600; S.h = 800; }
		if (d == 0x22) { S.x0 = S.par[0] | S.par[1] << 8; S.y0 = S.par[2] | S.par[3] << 8; S.w = S.par[4] | S.par[5] << 8; S.h = S.par[6] | S.par[7] << 8; }
		if (d == 0x20 || d == 0x22) S.x = S.y = 0;
		if (d == 0x33 && !S.copying) { S.copying = 1; S.line = 0; S.copy_ns = now_ns; }
		return;
	}
	switch (S.cmd) {
	case 0x27: S.par[S.npar++ & 7] = d; break;
	case 0x28: if (d) fprintf(stderr, "turned by the panel?\n"); break;
	case 0x2b: S.dither = d & 1; break;
	case 0x2c: S.bits = 1 << (d & 3); break;
	case 0x2d: if (d & 1 && !S.movie) pulse_ns = now_ns + 5000000; S.movie = d & 1; break;
	case 0x2e: S.fload = d & 1; break;
	case 0x20: case 0x22:
		for (int i = 8 / S.bits; i--; S.x++) {
			int v = d >> (i * S.bits) & ((1 << S.bits) - 1), *y = &S.y;
			if (S.x == S.w) { S.x = 0; ++*y; }
			if (*y >= S.h) { n_over++; return; }
			uint8_t *p = &ram[S.y0 + *y][S.x0 + S.x];
			*p = S.bits == 1 ? (keep ? (*p & 7) | v << 3 : v * 15) : S.bits == 2 ? (keep ? (*p & 3) | v << 2 : v * 5) : v;
		}
	}
}
void sim_flush(void)
{
	uint32_t s = sim_sio.gpio_set, c = sim_sio.gpio_clr; sim_sio.gpio_set = sim_sio.gpio_clr = 0;
	int was = S.wr;
	if (s & 1u << GPIO_LCD_WR) S.wr = 1;
	if (S.wr && !was && !S.cs) latch(S.data);
	if (s & 1u << GPIO_LCD_CS) { if (!S.cs && (S.cmd == 0x20 || S.cmd == 0x22) && left_b == 0) { end_load(); S.cmd = 0; } S.cs = 1; }
	if (s & 1u << GPIO_LCD_RS) S.rs = 1;
	if (c & 1u << GPIO_LCD_CS) S.cs = 0;
	if (c & 1u << GPIO_LCD_RS) S.rs = 0;
	if (c & 1u << GPIO_LCD_WR) S.wr = 0;
}
static void copied(void)
{
	S.copying = 0; n_copy++;
	for (int i = 0; i < 3; i++) if (!memcmp(glass, after[i], sizeof glass)) return;
	if (n_load) n_torn++;
}
static void step(uint32_t ns)			/* small steps */
{
	now_ns += ns;
	while (left_b && due <= now_ns) { S.data = *src++; latch(S.data); left_b--; due += S.byte_ns; }
	if (S.movie && now_ns >= pulse_ns) { pulse_ns += 32480000; S.next_ns = now_ns + t_copy * 1000ull; S.pulse = 1; if (S.irq && irq) irq(); }
	if (S.pulse && now_ns > pulse_ns - 32480000 + 100000) S.pulse = 0;
	if (S.movie && !S.copying && S.next_ns && now_ns >= S.next_ns) { S.copy_ns = S.next_ns; S.next_ns = 0; S.copying = 1; S.line = 0; }
	while (S.copying && now_ns >= S.copy_ns + S.line * 29375ull) {
		if (S.line == 800) { S.copy_ns = 0; copied(); break; }
		memcpy(glass[S.line], ram[S.line], 600); S.line++;
	}
}
void sim_ns(uint32_t ns) { sim_flush(); while (ns > 5000) { step(5000); ns -= 5000; } step(ns); }
void sim_us(uint32_t us) { sim_ns(us * 1000); }
uint32_t time_us_32(void) { sim_ns(100); return now_ns / 1000; }
bool gpio_get(uint p) { sim_ns(50); return p == GPIO_LCD_ACK ? S.cs || !S.copying : p == GPIO_LCD_OVSYNC ? S.pulse : 1; }
void gpio_put_masked64(uint64_t m, uint64_t v) { sim_flush(); S.data = v >> GPIO_LCD_D0 & 255; }
void gpio_put(uint p, bool v) { sim_flush(); if (p == GPIO_LCD_CS) S.cs = v; if (p == GPIO_LCD_RS) S.rs = v; if (p == GPIO_LCD_WR) S.wr = v; }
void gpio_set_irq_enabled(uint p, uint32_t e, bool on) { S.irq = on; }
void gpio_add_raw_irq_handler(uint p, void (*f)(void)) { irq = f; }
uint32_t gpio_get_irq_event_mask(uint p) { return GPIO_IRQ_EDGE_RISE; }
void pio_sm_set_clkdiv(PIO p, uint sm, float d) { S.byte_ns = 4 * d / 0.3; }
void dma_channel_set_read_addr(int ch, const void *a, bool t) { src = a; }
void dma_channel_set_trans_count(int ch, uint n, bool t)
{
	sim_flush(); left_b = 4 * n; due = now_ns + S.byte_ns; S.rs = 1;
	double min = !S.fload ? 250 : S.bits == 4 ? 62.5 : S.bits == 2 ? 125 : 250;
	if (S.byte_ns < min) { n_fast++; }
	if (S.cs) fprintf(stderr, "data without CSB\n");
}
bool dma_channel_is_busy(int ch) { sim_ns(200); return left_b != 0; }

/* ---- the machine and core 0's loop */
static vnbvga_t V; static uint32_t vr[65536]; static uint32_t make_us; static const char *out;
int sim_grey_render(vnbvga_t *v, uint8_t *a, uint8_t *b, int f, int all) { int r = vnbgrey_render(v, a, b, f, all); if (r) sim_us(make_us); return r; }
static void state(const char *n)
{
	FILE *f = fopen(n, "rb");
	if (!f) { perror(n); exit(1); }
	fread(V.sr, 1, sizeof V.sr + sizeof V.gr + sizeof V.cr + sizeof V.ar, f); V.ar_index = getc(f); V.dac_mask = getc(f);
	fread(V.dac, 1, 768, f); fread(V.vbe, 2, 11, f); fread(&V.vbe_start, 4, 1, f); fread(vr, 1, sizeof vr, f); fclose(f);
	V.pal_touched = V.font_touched = 1; memset((void *)V.dirty, 1, sizeof V.dirty);
}
static void run(uint32_t ms)
{
	static uint32_t t;
	for (uint64_t e = now_ns + ms * 1000000ull; now_ns < e;) {
		if (panel_poll() || time_us_32() - t > 40000) {
			int r; t = time_us_32();
			if (!grey_turn(&V, &r)) { r = vnbvga_render_1bpp(&V, frame, 800, 600, 100); if (r) sim_us(2000); }
			if (r) panel_changed(0, 599);
		}
		sim_us(250);
	}
}
static void picture(const char *n)		/* the glass, upright, 0..15 */
{
	char s[300]; snprintf(s, sizeof s, "%s/%s.pgm", out, n);
	FILE *f = fopen(s, "wb"); fprintf(f, "P5\n800 600\n255\n");
	for (int y = 0; y < 600; y++) for (int x = 0; x < 800; x++) putc(S.dither ? glass[x][599 - y] | 128 : glass[x][599 - y] >> 2, f);
	fclose(f);
}
static int bad;
static void want(const char *n, int ok) { printf("%-66s %s\n", n, ok ? "ok" : "WRONG"); bad += !ok; }
static int is_grey(void)
{
	static uint8_t a[60000], b[60000];
	memcpy(a, lcd_stage_a, 60000); memcpy(b, frame, 60000);
	for (int l = 0; l < 800; l++) for (int p = 0; p < 600; p++) if (glass[l][p] >> 2 != ((l < 400 ? a : b)[l % 400 * 150 + p / 4] >> (6 - 2 * (p & 3)) & 3)) return 0;
	return 1;
}
static int is_bits(void)
{
	static uint8_t f[60000]; int d = 0;
	V.force = 1; vnbvga_render_1bpp(&V, f, 800, 600, 100);
	for (int l = 0; l < 800; l++) for (int y = 0; y < 600; y++) d += (glass[l][599 - y] >> 3) != !(f[y * 100 + l / 8] >> (7 - (l & 7)) & 1);
	return !d;
}
static void cmd(int n, int a, int ms) { grey_cmd[1] = n; grey_cmd[2] = a; grey_cmd[0] = 1; run(ms); }
int main(int c, char **a)
{
	char s[200]; uint32_t e0 = 0;
	t_copy = atoi(a[1]); make_us = atoi(a[2]); grey_set.fast = atoi(a[3]); keep = atoi(a[4]); out = a[5];
	FILE *rom = fopen("../../../vgabios.bin", "rb"); static uint8_t r[65536]; if (!rom) { puts("no ../../../vgabios.bin"); return 1; } grey_font(r, fread(r, 1, 65536, rom));
	for (int i = 0; i < 800; i++) for (int j = 0; j < 600; j++) ram[i][j] = keep ? 7 : rand() & 15;
	vnbvga_init(&V, (uint8_t *)vr, sizeof vr); V.opt = VNB_BLACK_IS_1 | VNB_TEXT_NEGATIVE | VNB_ENLARGE;
	V.hold_cursor = V.hold_blink = 0;
	panel_pins(); panel_start(frame);
	state(a[6]); run(500);
	n_torn = 0;
	want("text on the glass", is_bits() && grey_stat.mode == 0);
	state(a[7]); run(300);
	want("first grey picture", is_grey() && grey_stat.mode == 2);
	picture("grey"); e0 = grey_stat.shown; uint32_t l0 = n_load; uint64_t t0 = now_ns;
	for (int i = 0; i < 60; i++) { state(a[7 + i % (c - 7)]); run(33); }
	printf("60 new pictures in %.2f s: %u shown, %u loads, load %u us (longest %u), late %u, skipped %u\n", (now_ns - t0) / 1e9, grey_stat.shown - e0, n_load - l0, grey_stat.load_us, grey_stat.load_max, grey_stat.late, debug_lcd_frames_skipped_busy);
	run(200); want("the last of them on the glass", is_grey());
	if (keep) grey_set.wash = 3;
	state(a[6]); run(300); want("text again", is_bits() && grey_stat.mode == 0);
	want("no lower bits of the grey picture left over", ({ int n = 0; for (int l = 0; l < 800; l++) for (int p = 0; p < 600; p++) n += keep ? (glass[l][p] & 4) != (glass[0][0] & 4) : glass[l][p] != 0 && glass[l][p] != 15; n == 0; }));
	for (int i = 0; i < 20; i++) { state(a[i & 1 ? 6 : 7]); run(20 + i * 17); }
	state(a[7]); run(300); want("20 switches of mode, quick ones too, then grey", is_grey());
	printf("torn or half-made pictures on the glass: %u of %u\n", n_torn, n_copy); bad += n_torn;
	cmd(P_LEVELS, 0, 700); picture("pat1");
	for (int i = 2; i <= 6; i++) { cmd(i, 0, 1500); sprintf(s, "pat%d", i); picture(s); if (i == P_MOVE) { uint32_t m = n_torn; run(500); want("moving bars not torn", n_torn == m); } if (i == P_PART) { uint32_t m = n_torn; run(500); want("moving window not torn", n_torn == m); } }
	cmd(P_ONEBIT, 0, 700); cmd(P_ONEBIT, 1, 700); picture("pat7");
	cmd(P_MATCH, 85 | 170 << 8, 900); picture("pat9");
	cmd(P_SCAN, 0, 300); printf("scan: %u pulses, period %u, copy from %u to %u us, pulse %u us\n", grey_stat.scan_n, grey_stat.scan_period, grey_stat.scan_down, grey_stat.scan_up, grey_stat.scan_pulse);
	cmd(0, 0, 600); want("patterns off: grey again", grey_stat.mode == 2 && is_grey());
	panel_hold = 1; run(100); panel_hold = 0;
	g_released = false; g_release = true; run(200); want("released for the machine's start", g_released && grey_stat.mode == 0 && !frame[1000] && glass[100][100] >> 3 == 1);
	grey_free(); state(a[6]); V.force = 1; run(200); want("text after it", is_bits());
	grey_set.off = 1; state(a[7]); run(300); want("grey off: the old way", is_bits() && grey_stat.mode == 0);
	printf("commands during a copy %u, loads faster than the data sheet allows %u, bytes too many %u, OVSYNC lost %u, forced %u, ACK found busy %u; to grey %u, to 1 bit %u, last switch %u us\n", n_early, n_fast, n_over,
		debug_lcd_sync_lost, grey_stat.forced, grey_stat.ack_busy, grey_stat.to_grey, grey_stat.to_1bit, grey_stat.switch_us);
	bad += n_early + n_fast + n_over + debug_lcd_sync_lost;
	puts(bad ? "FAILED" : "ALL OK");
	return bad != 0;
}
