/* net.h: what comes through the notebook's ESP32-C3: its modem is the PC's COM1, its Bluetooth mouse is a second source for the pointer.
 * wifi_link.c is the Mac firmware's (one line changed: all three mouse buttons); net.c is ours. */
#ifndef NET_H
#define NET_H
#include <stdint.h>
void net_start(void);	/* core 0, after panel_pins(); switches the ESP32 on, gives COM1 its line. Before the machine starts */
void net_poll(void);	/* core 0, all the time; never waits */
int net_waiting(void);	/* 1 = bytes lie there for COM1: the sleeping machine must wake (../apm) */

/* Read through the probe: pc.py net */
struct net_stat {
	volatile uint32_t answers, answer_us;		/* status frames from the ESP32, and when the last one came (time_us_32) */
	volatile uint32_t wifi, rssi, ip;		/* 3 = joined (Arduino's wl_status_t); signal in dBm (signed); own address, first byte lowest */
	volatile uint32_t bt_answers, bt_state, bt_why;	/* 0 no mouse paired, 1 paired but not here, 2 connecting, 3 connected, 4 pairing failed */
	volatile uint32_t ble_moves; volatile int32_t ble_x, ble_y;	/* takes with movement or a button; dots given to the pointer */
	volatile uint32_t ble_buttons;			/* bit 0 left, 1 right, 2 middle, as of now */
	volatile uint32_t to_pc, from_pc;		/* bytes through the two rings between the cores */
	volatile uint32_t in_max, out_max;		/* deepest they were */
	volatile uint32_t dropped;			/* bytes thrown away because nobody on the PC took any (see net.c) */
	volatile uint32_t poll_max;			/* longest net_poll(), us */
};
extern struct net_stat net_stat;
extern volatile int32_t net_ble_gain_q8;		/* dots for a mouse count, 256 = 1; the Mac firmware's value */
#endif
