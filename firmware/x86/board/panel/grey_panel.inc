/* grey_panel.inc: part of video_ls060.c (GREY=1). Loads of 2 bits a dot, the switch between them and the 1-bit pictures, test patterns.
 *
 * A grey picture is 800 gate lines of 150 bytes: lines 0-399 in lcd_stage_a, 400-799 in the 1-bit frame, both 60,000 bytes and both idle while grey is
 * shown. The load is two DMA runs one after the other; between them the PIO waits with WR high, which the panel does not mind.
 * Time: 800 x 600 dots at 8 dots in 267 ns = 16 ms, the same as a 1-bit picture, so everything lcd_movie_poll() does about tearing holds as it is.
 * For that the panel's high-speed mode must be on (FLOAD, Table 7-1: 125 ns a byte at 2 bits a dot, 62.5 at 4) and the PIO go twice as fast.
 *
 * The registers are written only while the panel is not copying its memory to the glass (10.4: no commands while ACK is low), with no load under way. The memory
 * keeps the old picture until the first load of the new kind, which runs behind the panel's copy as every load does: so nothing in between is seen. */
#pragma GCC push_options
#pragma GCC optimize("Os")
#include "grey.h"
#include "vnbgrey.h"
#ifdef MOCK_H				/* test/panelsim.c: takes simulated time */
int sim_grey_render(vnbvga_t *v, uint8_t *a, uint8_t *b, int flip, int all);
#define vnbgrey_render sim_grey_render
#endif
#define PTLAREA  0x27u
#define LDIMGPTL 0x22u
#define G_BYTES  VNBGREY_LINE
#define HALF_B   60000u
extern uint8_t frame[];				/* pcboot.c */
extern volatile uint32_t panel_hold;		/* panel.c */

uint32_t vnbgrey_work[VNBGREY_WORK / 4];
struct grey_stat grey_stat;
struct grey_set grey_set = { 0, 1, 4 };
volatile uint32_t grey_cmd[3];
static volatile bool g_release, g_released;
enum { M_1BIT, M_TO_GREY, M_GREY, M_TO_1BIT, M_PATTERN };
static struct {
	uint8_t kind, want;			/* bits a dot the panel is set to now; and is to be set to: 1, 2, 4 (4: its own dither may be on) */
	uint8_t dither, want_dither;
	uint8_t fast, redo;			/* redo: set the panel anew although nothing seems different (another speed) */
	uint8_t seg, segs;			/* pieces of the load begun, pieces in all */
	uint8_t same, washing, any;
	int8_t last;
	bool part, once, done;			/* pattern: a window only (LDIMGPTL); loaded once and kept; it (or the wash) has been */
	uint32_t piece, t_load, t_switch;
} G = { .kind = 1, .want = 1, .last = -1 };
static struct { uint32_t n, arg, t; bool up; } PT;	/* the test pattern */
enum { P_LEVELS = 1, P_16, P_OWN, P_TEXT, P_MOVE, P_PART, P_ONEBIT, P_SCAN, P_MATCH, P_LAST = P_MATCH };
static void pat_piece(uint8_t *d, unsigned piece);

static void grey_regs(uint8_t bits, uint8_t dither)
{
	bool fast = bits > 1 && grey_set.fast;

	lcd_write_u8(LCD_CMD_PRTCLSEL, bits >> 1);	/* 1, 2, 4 -> 000, 001, 010 */
	lcd_write_u8(LCD_CMD_DITHER, dither);
	lcd_write_u8(LCD_CMD_FLOAD, fast);
	pio_sm_set_clkdiv(lcd_pio, lcd_pio_sm, (float)clock_get_hz(clk_sys) / (LCD_PIO_TARGET_HZ * (fast ? 2.0f : 1.0f)));
	if (PT.n == P_PART) {			/* 200 dots of 200 gate lines, about the middle */
		static const uint8_t area[8] = { 200, 0, 300 & 255, 300 >> 8, 200, 0, 200, 0 };

		lcd_write_params(PTLAREA, area, 8);
	}
	G.kind = bits; G.dither = dither; G.fast = fast; G.redo = G.any = 0;
	G.done = false;
}

/* Is the panel copying? ACK says so while CSB is low (Table 10-4). Only without a load under way. */
static bool panel_copies(void)
{
	sio_hw->gpio_clr = lcd_cs_mask;
	lcd_wait_ns(1000);
	bool busy = !gpio_get(GPIO_LCD_ACK);
	sio_hw->gpio_set = lcd_cs_mask;
	lcd_wait_ns(200);
	return busy;
}

static bool __not_in_flash_func(grey_switching)(void)
{
	uint32_t now, since;

	if (g_release && !g_released && st != LOADING && G.want != 1) { G.want = 1; G.want_dither = 0; G.washing = 0; PT.n = 0; G.t_switch = time_us_32(); }
	if (G.kind == G.want && G.dither == G.want_dither && !G.redo) {
		if (g_release && !g_released && st != LOADING) {
			memset(frame, 0, HALF_B);
			for (int i = 0; i < 128; i++) umac_fb_dirty[i] = 1;
			grey_stat.mode = M_1BIT;
			__dmb();
			g_released = true;
		}
		return false;
	}
	if (st == LOADING || (G.washing && !G.done))
		return false;			/* the picture under way, or the wash, first */
	now = time_us_32();
	since = now - (debug_lcd_movie == 1 ? t_sync : t_disp);
	if (debug_lcd_movie == 1 && since > LCD_SYNC_LOST_US)
		return false;			/* lcd_movie_poll() sees to that */
	/* The copy takes 23.5 ms of the 32.5; if it begins with the pulse the last ms before the next one are free, by the clock and by ACK. If ACK says
	 * no then, the copy lies later: from there on any time will do at which ACK says yes. */
	bool last_ms = debug_lcd_movie == 1 ? since >= 26000u && since <= 31500u : since >= 28000u;
	if (!last_ms && !G.any)
		return true;
	if (panel_copies()) {
		grey_stat.ack_busy++;
		G.any = 1;
		if (!last_ms || now - G.t_switch < 200000u)
			return true;
		grey_stat.forced++;		/* ACK is not what the data sheet says: at the quietest time by the clock */
	}
	grey_regs(G.want, G.want_dither);
	G.washing = 0;
	grey_stat.switch_us = time_us_32() - G.t_switch;
	if (grey_stat.mode == M_TO_GREY) { grey_stat.mode = M_GREY; grey_stat.to_grey++; }
	if (grey_stat.mode == M_TO_1BIT || (G.kind == 1 && grey_stat.mode != M_PATTERN)) { grey_stat.mode = M_1BIT; grey_stat.to_1bit++; }
	return false;
}

static void __not_in_flash_func(piece_go)(const uint8_t *from)
{
	dma_channel_set_read_addr(lcd_dma_chan, from, false);
	dma_channel_set_trans_count(lcd_dma_chan, G.piece / 4u, true);
	G.seg++;
}

static bool __not_in_flash_func(grey_load)(void)
{
	if (G.kind == 1 && grey_stat.mode != M_PATTERN) { grey_stat.loads_1bit++; grey_stat.bytes = LCD_TOTAL_BYTES; G.seg = G.segs = 0; G.t_load = time_us_32(); return false; }
	G.seg = 0;
	G.piece = HALF_B;
	G.t_load = time_us_32();
	if (grey_stat.mode == M_PATTERN) {
		G.segs = G.kind;			/* 1, 2 or 4 times 60,000 bytes */
		if ((G.once && G.done) || (PT.n == P_MOVE && !PT.t)) {	/* the panel's memory keeps it, or it is not made yet: */
			G.segs = 0;		/* nothing is sent, but the driver goes its round */
			lcd_pins_to_pio();
			return true;
		}
		if (PT.n == P_PART && G.done) {
			/* a short load may meet the copy where a whole one runs behind it: gate lines 300-499 are free from 24 ms to 41 ms after the
			 * pulse, wherever between 0 and 9 ms the copy begins */
			while (debug_lcd_movie == 1 && time_us_32() - t_sync < 25000u) tight_loop_contents();
			PT.t++;
			G.part = true;
			G.segs = 1;
			G.piece = 200u / 4u * 200u;
		}
		if (PT.n != P_MOVE)
			pat_piece(lcd_stage_a, 0);
	} else
		G.segs = 2;
	lcd_start_command(G.part ? LDIMGPTL : LCD_CMD_LDIMG);
	lcd_pins_to_pio();
	piece_go(lcd_stage_a);
	grey_stat.loads++;
	grey_stat.bytes = G.piece * G.segs;
	return true;
}

static bool __not_in_flash_func(grey_more)(void)
{
	if (dma_channel_is_busy(lcd_dma_chan))
		return true;
	if (G.seg < G.segs) {
		uint8_t *d = grey_stat.mode == M_PATTERN ? (G.seg & 1 ? frame : lcd_stage_a) : G.washing ? lcd_stage_a : frame;

		if (grey_stat.mode == M_PATTERN && PT.n != P_MOVE)
			pat_piece(d, G.seg);
		piece_go(d);
		return true;
	}
	if (G.segs || G.kind == 1) {
		uint32_t us = time_us_32() - G.t_load;

		grey_stat.load_us = us;
		if (us > grey_stat.load_max) grey_stat.load_max = us;
	}
	if (G.segs || G.washing) G.done = true;
	return false;
}

static void pattern_begin(vnbvga_t *v);
static void scan(void);

int __not_in_flash_func(grey_turn)(struct vnbvga *v, int *drew)
{
	uint32_t t;
	int w;

	*drew = 0;
	if (g_release || !lcd_pio_dma_ready)
		return g_release;
	if (st == LOADING) {			/* late: the memory is being sent */
		if (grey_stat.mode) grey_stat.late++;
		return grey_stat.mode != M_1BIT;
	}
	if (grey_cmd[0] && grey_cmd[1] == P_SCAN) { scan(); grey_cmd[0] = 0; return 1; }
	if (grey_cmd[0]) { __dmb(); PT.n = grey_cmd[1]; PT.arg = grey_cmd[2]; pattern_begin(v); grey_cmd[0] = 0; return 1; }
	if (PT.n == P_MOVE && G.kind == 2 && !G.redo) {	/* made here, in the free time after a load */
		PT.t++;
		pat_piece(lcd_stage_a, 0);
		pat_piece(frame, 1);
	}
	if (PT.n)
		return 1;
	if (grey_stat.mode == M_TO_GREY || grey_stat.mode == M_TO_1BIT)
		return 1;
	w = grey_set.off ? 0 : vnbgrey_wants(v);
	/* the same answer twice before the panel is switched; until then the old picture stays */
	if (w >= 0 && w != (grey_stat.mode == M_GREY)) {
		if (w != G.last) { G.last = w; G.same = 0; return 1; }
		if (++G.same < 1) return 1;
		G.last = -1;
		G.t_switch = time_us_32();
		if (w) {
			t = time_us_32();
			*drew = vnbgrey_render(v, lcd_stage_a, frame, lcd_upside_down, 1);
			grey_stat.conv_us = time_us_32() - t;
			G.want = 2; G.want_dither = 0; G.redo = 1;
			grey_stat.mode = M_TO_GREY;
		} else {
			v->force = 1;		/* the 1-bit picture is drawn now, into the half that is not sent any more */
			*drew = vnbvga_render_1bpp(v, frame, 800, 600, 100);
			for (int i = 0; i < 128; i++) umac_fb_dirty[i] = 1;
			if (grey_set.wash < 4) { memset(lcd_stage_a, 0x55 * grey_set.wash, HALF_B); G.washing = 1; G.done = false; }
			G.want = 1; G.want_dither = 0;
			grey_stat.mode = M_TO_1BIT;
		}
		return 1;
	}
	G.last = -1;
	if (grey_stat.mode == M_1BIT)
		return 0;
	grey_stat.turns++;
	t = time_us_32();
	if ((*drew = vnbgrey_render(v, lcd_stage_a, frame, lcd_upside_down, 0))) {
		t = time_us_32() - t;
		grey_stat.shown++;
		grey_stat.conv_us = t;
		grey_stat.conv_sum += t;
		if (t > grey_stat.conv_max) grey_stat.conv_max = t;
	}
	return 1;
}

void grey_release(void)
{
	if (!lcd_pio_dma_ready || (panel_hold && grey_stat.mode == M_1BIT)) return;
	panel_hold = 0;
	g_released = false;
	__dmb();
	g_release = true;
	while (!g_released) tight_loop_contents();
}
void grey_free(void) { __dmb(); g_release = false; }

/* ---- test patterns: made gate line by gate line, in flash; the letters are the VGA BIOS's */

static const uint8_t *g_font;
void grey_font(const uint8_t *rom, uint32_t size)
{
	static const uint8_t A[16] = { 0, 0, 0x10, 0x38, 0x6c, 0xc6, 0xc6, 0xfe, 0xc6, 0xc6, 0xc6, 0xc6 };

	for (uint32_t i = 'A' * 16u; !g_font && i + 3056u < size; i++)
		if (!memcmp(rom + i, A, 16)) g_font = rom + i - 'A' * 16u;
}

static bool letter(const char *s, int x, int y, int big)	/* is there ink at x, y of the text? */
{
	if (x < 0 || y < 0 || y >= 16 * big || !g_font) return false;
	x /= big; y /= big;
	for (int i = x >> 3; i; i--, s++) if (!*s) return false;
	return *s && g_font[(uint8_t)*s * 16u + (unsigned)y] >> (7 - (x & 7)) & 1;
}
static unsigned digit2(char *s, unsigned n) { s[0] = n > 9 ? '0' + n / 10 : ' '; s[1] = '0' + n % 10; s[2] = 0; return n; }
static const uint8_t bay[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
static unsigned own(unsigned v, int x, int y, int two)	/* v 0..192, as vnbgrey.inc */
{
	static const uint8_t b2[4] = { 0, 2, 3, 1 };
	return (v + (two ? b2[(y & 1) * 2 + (x & 1)] * 16u + 8u : bay[y & 3][x & 3] * 4u + 2u)) >> 6;
}
/* the dot at x, y: 0..3 with 2 bits, 0..15 with 4, 0..1 with 1 */
static unsigned pat_dot(int x, int y)
{
	char s[3];
	unsigned n;

	switch (PT.n) {
	case P_LEVELS:				/* four bars, their numbers, a chessboard of 0 and 3 below */
		n = x / 200;
		digit2(s, n);
		if (y >= 500) return (x ^ y) & 1 ? 3 : 0;
		return letter(s, x - 200 * (int)n - 60, y - 200, 4) ? (n < 2 ? 3 : 0) : n;
	case P_16:				/* 4 bits a dot: 16 bars; below, the same with 1/4 of the steps */
		n = x / 50;
		digit2(s, n);
		if (letter(s, x - 50 * (int)n - 17, y - 250, 1)) return n < 8 ? 15 : 0;
		return n;
	case P_OWN:				/* above 13 steps in 2 x 2, below 49 in 4 x 4 (a ramp), between them the plain levels */
		if (y < 280) {
			n = x * 13 / 800;
			digit2(s, n);
			if (letter(s, x - (int)n * 800 / 13 - 20, y - 130, 1)) return n < 6 ? 3 : 0;
			return own(n * 16, x, y, 1);
		}
		if (y < 320) return x / 200;
		return own(x * 192 / 799, x, y, 0);
	case P_TEXT: {				/* 13 greys, black and white letters on each, at both sizes of the PC's text */
		static const char t[] = "The quick brown fox jumps over the lazy dog 0123456789";
		int r = y / 46;
		if (r > 12) return 0;
		y -= r * 46;
		if (x < 400 ? letter(t, x - 6, y - 14, 1) : letter(t, x - 406, y - 14, 1)) return x < 400 ? 0 : 3;
		return own(r * 16, x, y, 0);
	}
	case P_MOVE: {				/* a white, a black and two grey bars on a ramp, 8 dots a picture */
		int b = (x + 1600 - (int)(PT.t * 8u % 800u)) % 800;
		if (y > 80 && y < 520 && b < 160) return b < 40 ? 3 : b < 80 ? 0 : b < 120 ? 2 : 1;
		return own(y * 192 / 599, x, y, 0);
	}
	case P_PART: return ((x ^ y) >> 4 & 1) ? 1 : 2;	/* the whole screen, once; then the window moves over it */
	case P_ONEBIT:				/* first in 2 bits: the four levels as bars; then in 1 bit: white above, black below */
		if (G.kind == 1) return y < 300;
		return x / 200;
	case P_MATCH:				/* level 1 and 2 against fine patterns of black and white: arg = their share of white, 0..255: 1 | 2 << 8 */
		n = x >= 400;
		if ((x % 400) >= 100 && (x % 400) < 300 && y >= 150 && y < 450) return n + 1;
		return bay[y & 3][x & 3] * 16u + 8u < (n ? PT.arg >> 8 & 255 : PT.arg & 255) ? 3 : 0;
	default: return 0;
	}
}
/* piece k of the picture as the panel is set now: 60,000 bytes; the panel's gate line 0 is the left column, its first dot the lowest */
static void pat_piece(uint8_t *d, unsigned k)
{
	unsigned bits = G.kind, bytes = 75u * bits, lines = HALF_B / bytes;

	if (G.part) {				/* the window: level by its corner, a frame around it */
		for (unsigned l = 0; l < 200; l++) for (unsigned i = 0; i < 50; i++)
			*d++ = l < 4 || l > 195 || !i || i == 49 ? 0xff : (l + 2u * PT.t) & 16u ? 0x00 : 0x1b;
		return;
	}
	if (PT.n == P_MOVE && PT.t > 1) {	/* only what moved: 8 columns at each edge of a bar; the rest is there from the first time */
		for (int e = 0; e <= 4; e++) for (int i = -8; i < 8; i++) {
			unsigned x = (PT.t * 8u + 40u * (unsigned)e + 800u + (unsigned)i) % 800u, col = lcd_upside_down ? 799u - x : x;
			if (col / lines != k) continue;
			for (int y = 80; y < 524; y++) {
				unsigned p = lcd_upside_down ? y : 599 - y, sh = 6u - 2u * (p & 3u);
				uint8_t *q = d + col % lines * bytes + p / 4u;
				*q = (uint8_t)((*q & ~(3u << sh)) | pat_dot(x, y) << sh);
			}
		}
		return;
	}
	for (unsigned l = k * lines; l < (k + 1) * lines; l++) for (unsigned i = 0; i < bytes; i++) {
		unsigned b = 0, n = 8u / bits;
		for (unsigned j = 0; j < n; j++) {
			int p = (int)(i * n + j);
			b = b << bits | pat_dot(lcd_upside_down ? 799 - (int)l : (int)l, lcd_upside_down ? p : 599 - p);
		}
		*d++ = (uint8_t)b;
	}
}
/* When does the panel copy? CSB low for four periods, ACK and OVSYNC watched (blocks core 0 for 0.15 s; the old picture stays) */
static void scan(void)
{
	uint32_t t0 = time_us_32(), rise = 0, n = 0;
	bool ack0, vs0, any = false;

	sio_hw->gpio_clr = lcd_cs_mask;
	lcd_wait_ns(1000);
	ack0 = gpio_get(GPIO_LCD_ACK); vs0 = gpio_get(GPIO_LCD_OVSYNC);
	grey_stat.scan_down = grey_stat.scan_up = grey_stat.scan_pulse = grey_stat.scan_period = 0;
	while (time_us_32() - t0 < 150000u) {
		bool a = gpio_get(GPIO_LCD_ACK), o = gpio_get(GPIO_LCD_OVSYNC);
		uint32_t t = time_us_32();

		if (o && !vs0) { if (any) grey_stat.scan_period = t - rise; rise = t; any = true; n++; }
		if (!o && vs0 && any) grey_stat.scan_pulse = t - rise;
		if (a != ack0 && any) *(a ? &grey_stat.scan_up : &grey_stat.scan_down) = t - rise;
		ack0 = a; vs0 = o;
	}
	sio_hw->gpio_set = lcd_cs_mask;
	lcd_wait_ns(200);
	grey_stat.scan_n = n;
}
static void pattern_begin(vnbvga_t *v)
{
	if (PT.n > P_LAST) PT.n = 0;
	grey_stat.pattern = PT.n;
	PT.t = 0;
	G.part = false; G.washing = 0; G.last = -1;
	G.t_switch = time_us_32();
	if (!PT.n) {				/* the guest's picture again, in 1 bit first; if it is a grey one, that is the next step */
		if (grey_stat.mode != M_PATTERN) return;
		v->force = 1;
		vnbvga_render_1bpp(v, frame, 800, 600, 100);
		for (int i = 0; i < 128; i++) umac_fb_dirty[i] = 1;
		grey_stat.mode = G.kind == 1 ? M_1BIT : M_TO_1BIT;
		G.want = 1; G.want_dither = 0;
		return;
	}
	grey_stat.mode = M_PATTERN;
	G.want = PT.n == P_16 ? 4 : 2;
	G.want_dither = PT.n == P_16 && !PT.arg;	/* arg 1: the 16 bars with the panel's dither off */
	G.once = PT.n != P_MOVE && PT.n != P_PART;
	G.done = false;
	if (PT.n == P_ONEBIT && PT.arg) G.want = 1;	/* the second half of it: pattern 7 with 1, after 7 with 0 */
	G.redo = 1;
}
#pragma GCC pop_options
