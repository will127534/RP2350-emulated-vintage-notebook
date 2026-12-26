/* input.c: see input.h. Core 0 reads the devices and fills two queues, the machine's core empties them; one writer and one reader each. */
#include <stdbool.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/i2c.h"
#include "hardware/sync.h"
#include "kbd_i2c.h"
#include "trackpad.h"
#include "hid.h"
#include "vnbpc.h"
#include "input.h"

struct input_stat input_stat;
volatile uint32_t input_win_accel = 4;
#define S input_stat

#if SETUPAPP
volatile uint32_t input_hush;		/* a password is being typed (../net/setup.h): the log keeps no keys */
#else
#define input_hush 0
#endif
static void note(uint32_t what, uint32_t a)	/* core 0 and core 1: a lost line in the log does not matter */
{
	uint32_t i = S.n_log++ & 15;
	S.log[i].us = time_us_32(); S.log[i].what = what; S.log[i].a = input_hush ? 0 : a;
}

/* ---- the queues */
#define KQ 64u
#define MQ 128u
static volatile uint16_t kq[KQ];		/* scan code, bit 15 = make */
static volatile uint32_t kq_w, kq_r;
static struct { volatile int16_t dx, dy; volatile uint8_t is_button, down; } mq[MQ];
static volatile uint32_t mq_w, mq_r;

static bool put_key(uint32_t v)
{
	if (kq_w - kq_r == KQ) { S.full++; return false; }
	kq[kq_w % KQ] = v; __dmb(); kq_w++;
	return true;
}
static bool put_mouse(int dx, int dy, int is_button, int down)
{
	if (mq_w - mq_r == MQ) { S.full++; return false; }
	uint32_t i = mq_w % MQ;
	mq[i].dx = dx; mq[i].dy = dy; mq[i].is_button = is_button; mq[i].down = down; __dmb(); mq_w++;
	return true;
}

/* ---- keyboard: HID usages (what the keyboard sends) to scan codes of set 1; 0x1xx = with E0 in front, 0xE1 = Pause */
static const uint16_t sc_of[256] = {
	[0x04] = 0x1e, 0x30, 0x2e, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,	/* a - m */
	0x31, 0x18, 0x19, 0x10, 0x13, 0x1f, 0x14, 0x16, 0x2f, 0x11, 0x2d, 0x15, 0x2c,		/* n - z */
	0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b,				/* 1 - 0 */
	0x1c, 0x01, 0x0e, 0x0f, 0x39,								/* Enter Esc Backspace Tab Space */
	0x0c, 0x0d, 0x1a, 0x1b, 0x2b, 0x2b, 0x27, 0x28, 0x29, 0x33, 0x34, 0x35, 0x3a,		/* - = [ ] \ # ; ' ` , . / CapsLock */
	0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58,			/* F1 - F12 */
	0x137, 0x46, 0xe1, 0x152, 0x147, 0x149, 0x153, 0x14f, 0x151,				/* PrtSc Scroll Pause Ins Home PgUp Del End PgDn */
	0x14d, 0x14b, 0x150, 0x148,								/* right left down up */
	0x45, 0x135, 0x37, 0x4a, 0x4e, 0x11c, 0x4f, 0x50, 0x51, 0x4b, 0x4c, 0x4d, 0x47, 0x48, 0x49, 0x52, 0x53, 0x56,	/* number pad */
	[0xe0] = 0x1d, 0x2a, 0x38, 0, 0x11d, 0x36, 0x138, 0,					/* Ctrl Shift Alt (GUI), left and right */
};
#define GUI 0x88u
#define CTRL 0x11u
/* The keyboard's "command" key (GUI) means nothing to Windows 3.1: held down, it gives the PC keys this keyboard has not got */
static uint32_t gui_layer(uint32_t u, uint32_t mod)
{
	switch (u) {
	case 0x0c: return 0x152;			/* I: Insert */
	case 0x13: return 0x137;			/* P: Print Screen */
	case 0x05: return mod & CTRL ? 0x146 : 0xe1;	/* B: Pause, with Ctrl Break */
	case 0x06: return 0x3a;				/* C: Caps Lock */
	case 0x11: return 0x45;				/* N: Num Lock */
	case 0x16: return 0x46;				/* S: Scroll Lock */
	}
	return 0;
}
#define NO_CODE 0xffffu
static uint16_t held[256];			/* what was sent for a key that is down, so that the same code is let go */
static uint8_t want_mod_[INPUT_SRC], want_[INPUT_SRC][6];	/* what is down on each keyboard: 0 the built-in one, the others come from ../usb */
static bool changed;

static bool is_down(uint32_t u)
{
	for (int s = 0; s < INPUT_SRC; s++) {
		if (u >= 0xe0) { if (u < 0xe8 && want_mod_[s] >> (u - 0xe0) & 1) return true; continue; }
		for (int i = 0; i < 6; i++) if (want_[s][i] == u) return true;
	}
	return false;
}
static bool press(uint32_t u, uint8_t want_mod)
{
	if (u < 4 || held[u]) return true;
	uint32_t c = want_mod & GUI && u < 0xe0 ? gui_layer(u, want_mod) : sc_of[u];
	if (c && !put_key(c | 0x8000)) return false;
	held[u] = c ? c : NO_CODE;
	S.makes++; S.last_hid = input_hush ? 0 : u; note(1, u);
	if (!c && u != 0xe3 && u != 0xe7) S.unmapped++;
	return true;
}
static void keys(void)				/* what was let go first, then the modifiers, then the keys */
{
	for (uint32_t u = 4; u < 256; u++)
		if (held[u] && !is_down(u)) {
			if (held[u] != NO_CODE && !put_key(held[u])) return;
			held[u] = 0;
			S.breaks++; note(2, u);
		}
	for (uint32_t u = 0xe0; u < 0xe8; u++) if (is_down(u) && !press(u, 0)) return;
	for (int s = 0; s < INPUT_SRC; s++)
		for (int i = 0; i < 6; i++) if (!press(want_[s][i], s ? 0 : want_mod_[0])) return;	/* the second layer is the built-in keyboard's alone */
	changed = false;
}

/* ---- what the two drivers call (in the Mac firmware: hid.c) */
bool hid_kbd_usb_mounted(void) { return false; }	/* the USB side is not switched on */
int hid_kbd_backlight_get(void) { return -1; }		/* the keyboard keeps its own light */
void hid_kbd_report(uint8_t modifiers, const uint8_t k[6])
{
	input_keys(0, modifiers, k);
}
void input_keys(uint32_t src, uint8_t modifiers, const uint8_t k[6])
{
	if (src >= INPUT_SRC || k[0] == 1) return;	/* too many keys at once: the keyboard cannot tell which */
	static bool first_seen;
	if (!src && !first_seen) {		/* a key that is down as the machine starts (held for the chooser: M, P) is not typed: it sends nothing, and neither does letting it go */
		first_seen = true;
		if (time_us_64() < 3000000) {
			for (uint32_t i = 0; i < 8; i++) if (modifiers >> i & 1) held[0xe0 + i] = NO_CODE;
			for (int i = 0; i < 6; i++) if (k[i] >= 4) held[k[i]] = NO_CODE;
		}
	}
	want_mod_[src] = modifiers;
	memcpy(want_[src], k, 6);
	changed = true;
	keys();
}
static int acc_x, acc_y, button, button_sent;	/* buttons: 1 left, 2 right, 4 middle, of all devices together */
static uint8_t button_[INPUT_SRC];
static int button2;				/* the second mouse's: either may press */
static void flush_mouse(void)
{
	if (acc_x | acc_y) {
		if (!put_mouse(acc_x, acc_y, 0, 0)) return;
		acc_x = acc_y = 0;
	}
	if ((button | button2) != button_sent && put_mouse(0, 0, 1, button | button2)) button_sent = button | button2;
}
void hid_mouse_inject_move(int dx, int dy)
{
	S.moves++; S.sum_x += dx; S.sum_y += dy;
	acc_x += dx; acc_y += dy;
	flush_mouse();
}
static void set_buttons(uint32_t src, uint32_t b)
{
	if (button_[src] == b) return;
	if (b & ~button_[src]) S.downs++; else S.ups++;
	button_[src] = b;
	button = 0;
	for (int s = 0; s < INPUT_SRC; s++) button |= button_[s];
	note(4, button);
}
void input_mouse2(int dx, int dy, int buttons) { acc_x += dx; acc_y += dy; button2 = buttons & 7; flush_mouse(); }
void hid_mouse_set_pad_button(int b)
{
	set_buttons(0, !!b);
	flush_mouse();
}
void input_mouse(uint32_t src, int dx, int dy, uint32_t buttons)
{
	if (src >= INPUT_SRC) return;
	acc_x += dx; acc_y += dy;
	if (dx | dy) { S.moves++; S.sum_x += dx; S.sum_y += dy; }
	set_buttons(src, buttons);
	flush_mouse();
}
void input_gone(uint32_t src)			/* pulled out: nothing stays down */
{
	static const uint8_t none[6];
	input_keys(src, 0, none);
	input_mouse(src, 0, 0, 0);
}

/* ---- the same calls made from the probe, to try everything behind the two devices without hands. kind 1: key b with the modifiers a, 40 ms;
 * 2: move a, b dots; 3: a clicks, 60 ms down, 60 ms up */
volatile struct { uint32_t go; int32_t kind, a, b; } input_test;
static void test(void)
{
	static uint32_t t, clicks; static bool key;
	static const uint8_t none[6];
	if (key && time_us_32() - t > 40000) { key = false; hid_kbd_report(0, none); }
	if (clicks && time_us_32() - t > 60000) { t = time_us_32(); clicks--; hid_mouse_set_pad_button(clicks & 1); }
	if (!input_test.go || key || clicks) return;
	S.tests++; t = time_us_32();
	if (input_test.kind == 1) { uint8_t k[6] = { input_test.b }; key = true; hid_kbd_report(input_test.a, k); }
	else if (input_test.kind == 2) hid_mouse_inject_move(input_test.a, input_test.b);
	else if (input_test.kind == 3) clicks = 2 * input_test.a;
	input_test.go = 0;
}

void input_start(void)				/* as the Mac firmware's main(): the codec on this bus stays in reset, the clock chip is not asked */
{
	i2c_init(i2c0, 100 * 1000);
	gpio_set_function(PICO_DEFAULT_I2C_SDA_PIN, GPIO_FUNC_I2C);
	gpio_set_function(PICO_DEFAULT_I2C_SCL_PIN, GPIO_FUNC_I2C);
}
void input_poll(void)
{
	trackpad_poll();
	if (!trackpad_bus_busy()) kbd_i2c_poll();	/* it waits for its answer, and would cut a trackpad transfer off */
	if (changed) keys();
	flush_mouse();
	test();
}

int __not_in_flash_func(input_waiting)(void) { return kq_r != kq_w || mq_r != mq_w; }

/* ---- the machine's core */
/* the count that makes Windows move `*d` dots or, if none does, nearly; the rest stays in *d */
static int counts(int *d)
{
	int lim = input_win_accel, a = *d < 0 ? -*d : *d, c, moved;
	if (!lim) { c = a > 120 ? 120 : a; moved = c; }
	else if (a < lim) moved = c = a;
	else if (a < 2 * lim) moved = c = lim - 1;
	else { c = a / 2 > 120 ? 120 : a / 2; moved = 2 * c; }
	if (*d < 0) { *d += moved; return -c; }
	*d -= moved;
	return c;
}
void __not_in_flash_func(input_feed)(void)
{
	static int x, y, but;
	if (kq_r != kq_w && pc_key_room()) {
		__dmb();
		uint32_t v = kq[kq_r % KQ];
#if SETUPAPP
		kq[kq_r % KQ] = 0;
#endif
		__dmb(); kq_r++;
		pc_key(v & 0x7fff, v >> 15);
		if (v >> 15) S.sc_makes++; else S.sc_breaks++;
		note(3, v);
	}
	if (mq_r == mq_w && !(x | y)) return;
	int ready = pc_mouse_ready();
	S.mouse_on = ready >= 0;
	if (!ready) return;
	int was = but;
	while (mq_r != mq_w) {
		__dmb();
		uint32_t i = mq_r % MQ;
		if (mq[i].is_button) {
			if (ready > 0 && (x | y)) break;	/* the movement before it first */
			but = mq[i].down;
			__dmb(); mq_r++;
			break;
		}
		x += mq[i].dx; y += mq[i].dy;
		__dmb(); mq_r++;
	}
	if (ready < 0) { x = y = 0; S.unheard++; return; }	/* not even the button: the controller would make a packet of it */
	int cx = counts(&x), cy = counts(&y);
	pc_mouse(cx, cy, but);
	S.pk++; S.pk_x += cx; S.pk_y += cy;
	if (but & ~was) S.pk_downs++;
}
