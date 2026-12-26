/* usb.h: USB keyboards, mice and sticks for the PC. Host only, with TinyUSB, all of it on core 0. */
#ifndef USB_H
#define USB_H
#include <stdint.h>
#include <stdbool.h>

void usb_start(bool cold);	/* core 0, after input_start(); cold: the chip has just got its power, so the port power was off before */
void usb_poll(void);		/* core 0, all the time; never waits */

/* the stick as a second hard disk: the machine's core */
uint32_t usb_disk_boot(void);	/* when the PC starts: sectors of the stick, 0 = none. Waits (at most 1.8 s after power-on) until it is clear */
int usb_disk_io(uint32_t lba, uint32_t n, uint8_t *buf, int write);	/* 0 = good; comes back in any case */

/* ---- inside usb/ */
void usb_pause(void);			/* one round of TinyUSB, then the rest of core 0; only from usb_disk_task() */
void usb_again(void);			/* switch the ports off and on */
bool usb_quiet(void);			/* everything that was plugged in at the start has been looked at */
void usb_disk_task(void);
void usb_disk_gone(void);
bool usb_disk_asked(void);
void usb_hid_task(void);
void usb_hid_gone(void);
void usb_hid_inject(int kind, int a, int b);
void usb_note(uint32_t what, uint32_t a);

/* Read through the probe: pc.py usb */
struct usb_stat {
	volatile uint32_t role;		/* 0 off, 1 host */
	volatile uint32_t power, id;	/* the port power as switched, the USB_ID line (0 = an adapter that says "you are the host") */
	volatile uint32_t starts, again;	/* times the host side was started; of them because it was stuck */
	volatile uint32_t attaches, removes, mounts, umounts;	/* something on a port, gone, understood, left */
	volatile uint32_t reports, kbd, mouse, own, other;	/* HID reports; of them: keyboards, mice, the notebook's own keyboard (not used), anything else */
	volatile uint32_t w_ctrl, w_enum, w_hub;	/* watches: a request without an answer, an enumeration that stopped, a hub not listened to */
	volatile uint32_t asserts, assert_pc;
	volatile uint32_t max_us;	/* the longest usb_poll() */
	volatile uint32_t stack_free;	/* bytes never used */
	volatile uint32_t lamps;	/* sent to the keyboards */
	struct { volatile uint32_t id, where, what; } dev[5];	/* vid << 16 | pid; hub << 16 | port << 8 | speed (0 full, 1 low); interfaces: 1 keyboard, 2 mouse, 4 other HID, 8 stick, 80h there */
	volatile uint32_t n_log;
	struct { uint32_t us, what, a; } log[16];
};
extern struct usb_stat usb_stat;
enum { UL_START = 1, UL_STOP, UL_ATTACH, UL_REMOVE, UL_MOUNT, UL_UMOUNT, UL_CTRL, UL_ENUM, UL_HUB, UL_STICK, UL_STICK_GONE, UL_STICK_ERR };

struct usb_disk_stat {
	volatile uint32_t state;	/* 0 no stick, 1 there, 2 read and known, 3 cannot be used */
	volatile uint32_t blocks, block_size, id;
	volatile uint32_t pc_blocks, pc_id;	/* what the PC was started with */
	volatile uint32_t mode;		/* for the PC: 0 nothing, 1 read and write, 2 read only (it was pulled and came back), 3 another stick */
	volatile uint32_t reads, writes, sec_r, sec_w, retries, errors, timeouts, refused;
	volatile uint32_t busy_ms, max_ms, waited_ms;	/* moving sectors; the longest request; at the PC's start */
};
extern struct usb_disk_stat usb_disk_stat;
#endif
