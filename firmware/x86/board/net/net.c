/* net.c: see net.h. wifi_link.c wants its interrupt and its callers on one core: core 0. The machine runs on core 1 and must not wait, so
 * two rings lie between, one writer and one reader each. Core 0 may be away for 34 ms (a whole picture drawn): at 115200 that is 390 bytes. */
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "hardware/uart.h"
#include "umac.h"
#include "wifi_link.h"
#include "uart.h"
#include "net.h"
#if INPUT
#include "input.h"
#endif
#if SETUPAPP
#include "setup.h"
#else
#define setup_quiet() 0
#endif

struct net_stat net_stat;
#define S net_stat
volatile int32_t net_ble_gain_q8 = 420;		/* 1.64, HID_MOUSE_GAIN_Q8 of the Mac firmware at 800 x 600 */
static const struct umac_serial *link;
void umac_set_serial(const struct umac_serial *s) { link = s; }

#define INN 1024u		/* to the PC */
#define OUTN 512u		/* from the PC */
static uint8_t in[INN], out[OUTN];
static volatile uint32_t in_w, in_r, out_w, out_r;

/* ---- the machine's core */
static int __not_in_flash_func(tx_room)(void) { return out_w - out_r < OUTN; }
static void __not_in_flash_func(tx)(uint8_t c) { out[out_w % OUTN] = c; __dmb(); out_w++; }
static int __not_in_flash_func(rx_avail)(void) { return in_w != in_r; }
static uint8_t __not_in_flash_func(rx)(void) { __dmb(); uint8_t c = in[in_r % INN]; __dmb(); in_r++; return c; }

/* ---- core 0 */
void net_start(void)
{
	static const pc_serial com1 = { tx_room, tx, rx_avail, rx };
	extern volatile uint32_t wifi_link_frame_gap_us;
	wifi_link_init();
	wifi_link_frame_gap_us = 0;	/* the pause was the Mac's serial chip's; ours brings bytes at the speed of the line (../../pc/uart.c) */
	pc_com1(&com1);
}
static void state(uint32_t now)
{
	static uint32_t seen, asked; static bool first = true;
	const struct wifi_link_state *w = &wifi_link_state;
	if (w->status_seq != seen) {
		seen = w->status_seq;
		S.wifi = w->status; S.rssi = (int32_t)w->rssi; S.ip = w->ip[0] | w->ip[1] << 8 | w->ip[2] << 16 | (uint32_t)w->ip[3] << 24;
		S.answer_us = now; S.answers = seen;
	}
	S.bt_answers = w->bt_seq; S.bt_state = w->bt_state; S.bt_why = w->bt_why;
	if (!setup_quiet() && (first || now - asked > 5000000u)) {	/* wifi_link_poll() asks for the Wi-Fi, this for the mouse */
		static const uint8_t ask[] = { 'B', 's' };
		first = false; asked = now;
		wifi_link_send(ask, 2);
	}
}
static void __not_in_flash_func(mouse)(void)
{
	static int fx, fy, was;
	int x, y, b;
	wifi_link_mouse_take(&x, &y, &b);
	if (!(x | y) && b == was) return;
	fx += x * net_ble_gain_q8; fy += y * net_ble_gain_q8;
	x = fx / 256; y = fy / 256;
	fx -= x * 256; fy -= y * 256;
	was = b;
	S.ble_moves++; S.ble_x += x; S.ble_y += y; S.ble_buttons = b;
#if INPUT
	input_mouse2(x, y, b);
#endif
}
int __not_in_flash_func(net_waiting)(void) { return in_w != in_r; }
void __not_in_flash_func(net_poll)(void)
{
	static uint32_t took, last_r;
	uint32_t now = time_us_32(), n;
	if (!S.answers) while (link->rx_avail()) link->rx();	/* the ESP32 is starting: its pin's first edge reads as a byte */
	while (in_w - in_r < INN && link->rx_avail()) { in[in_w % INN] = link->rx(); __dmb(); in_w++; S.to_pc++; }
	/* The modem, while a call is up, takes AT for a command only when both letters come in one piece after a quiet second (its main.cpp). One by one they
	 * may be read apart: so after a pause the first bytes wait up to 1 ms for company. */
	static uint32_t sent_at, first_at; static bool waiting;
	if (out_w == out_r) waiting = false;
	else if (now - sent_at > 500000u && out_w - out_r < 4u) {
		if (!waiting) { waiting = true; first_at = now; }
		if (now - first_at < 1000u) goto held;
	}
	if (out_w != out_r) { sent_at = now; waiting = false; }
	while (out_w != out_r && link->tx_space()) { __dmb(); uint8_t c = out[out_r % OUTN]; __dmb(); out_r++; link->tx(c); S.from_pc++; }
held:
	if ((n = in_w - in_r) > S.in_max) S.in_max = n;
	if ((n = out_w - out_r) > S.out_max) S.out_max = n;
	/* The mouse's frames come through the same wire. When nobody on the PC reads COM1 and the link's own 8 KB are full as well, RTS stops
	 * the ESP32 and the mouse with it: then, after 2 s, what lies there is thrown away, as a real port's overrun would. */
	if (in_r != last_r || in_w == in_r) { last_r = in_r; took = now; }
	else if (now - took > 2000000u && in_w - in_r == INN && !(uart_get_hw(uart1)->imsc & UART_UARTIMSC_RXIM_BITS)) {
		while (link->rx_avail()) { link->rx(); S.dropped++; }
		took = now;
	}
#if SETUPAPP
	setup_poll();
#endif
	if (!setup_quiet()) wifi_link_poll();
	state(now);
	mouse();
	if ((n = time_us_32() - now) > S.poll_max) S.poll_max = n;
}
