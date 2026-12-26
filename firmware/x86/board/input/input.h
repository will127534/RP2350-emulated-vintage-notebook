/* input.h: the notebook's keyboard and trackpad as the PC's keyboard and PS/2 mouse. The drivers are the Mac firmware's (kbd_i2c.c, trackpad.c, unchanged). */
#ifndef INPUT_H
#define INPUT_H
#include <stdint.h>
void input_start(void);		/* core 0, after panel_pins(): I2C0 at 100 kHz */
void input_poll(void);		/* core 0, all the time; at most 1.4 ms (a whole keyboard report) */
void input_mouse2(int dx, int dy, int buttons);	/* core 0: a second mouse beside the trackpad: dots, bit 0 left 1 right 2 middle (net/net.c) */
int input_waiting(void);	/* 1 = something lies there for input_feed(): the sleeping machine must wake (../apm) */
void input_feed(void);		/* the machine's core, between slices: hands events to pc_key and pc_mouse */

/* Other keyboards and mice, on core 0 (../usb). Each has a number of its own, below INPUT_SRC; 0 is the built-in keyboard and trackpad. A key or button is down for
 * the PC as long as it is down on any of them. */
#define INPUT_SRC 9
void input_keys(uint32_t src, uint8_t modifiers, const uint8_t k[6]);	/* the whole state each time, as a USB boot report */
void input_mouse(uint32_t src, int dx, int dy, uint32_t buttons);	/* dots; 1 left, 2 right, 4 middle */
void input_gone(uint32_t src);

/* Read (and input_test written) through the probe: pc.py input. In the order the events pass through */
struct input_stat {
	volatile uint32_t makes, breaks;	/* keys pressed and let go, as the keyboard reported them */
	volatile uint32_t unmapped, last_hid;	/* keys the PC has no code for; the last key's HID usage */
	volatile uint32_t sc_makes, sc_breaks;	/* handed to the PC's keyboard controller */
	volatile uint32_t moves;		/* movements from the trackpad */
	volatile int32_t sum_x, sum_y;		/* of them, in dots */
	volatile uint32_t downs, ups;		/* button */
	volatile uint32_t pk;			/* mouse packets given to the PC */
	volatile int32_t pk_x, pk_y;		/* their sums, in mouse counts */
	volatile uint32_t pk_downs;
	volatile uint32_t mouse_on, unheard;	/* has the guest switched its mouse on; events that came while it had not */
	volatile uint32_t full;			/* times a queue was full */
	volatile uint32_t tests, n_log;
	struct { uint32_t us, what, a; } log[16];	/* what: 1 key down, 2 key up (a = HID usage), 3 scan code to the PC (a: bit 15 = make), 4 buttons */
};
extern struct input_stat input_stat;
extern volatile uint32_t input_win_accel;	/* Windows doubles a mouse step of this many counts and more: undone here, so that a dot of the trackpad driver is a dot; 0: do not */
#endif
