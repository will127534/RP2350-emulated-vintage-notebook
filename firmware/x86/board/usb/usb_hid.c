/* usb_hid.c: USB keyboards and mice into the PC's queues (../input/input.c). The callbacks are the Mac firmware's hid.c, what they do with a report is
 * ours: each device is a source of its own there, so that several keyboards and mice, and the built-in ones, work side by side. */
#include <string.h>
#include "pico/stdlib.h"
#include "tusb.h"
#include "host/hcd.h"
#include "input.h"
#include "vnbpc.h"
#include "usb.h"
#define S usb_stat

#define MAX_REPORT 4
enum { KBD = 1, MOUSE = 2, OTHER = 4 };
static struct {
	uint8_t addr, inst, what, own, n;	/* own: the notebook's own keyboard, which comes over I2C as well (hub port 4) */
	uint8_t lamps;				/* as last sent */
	tuh_hid_report_info_t info[MAX_REPORT];	/* only for devices without the simple "boot" reports */
} hid[CFG_TUH_HID];
#define SRC(i) ((i) + 1)			/* source 0 is the built-in keyboard and trackpad */

/* As on the Mac: 800 + 600 dots for its 512 + 342; one count of the mouse = 1.64 dots. The probe can change it */
volatile int32_t usb_mouse_gain_q8 = ((800 + 600) * 256 + (512 + 342) / 2) / (512 + 342);
volatile uint32_t usb_own_keys;	/* 1: take the built-in keyboard's keys from USB as well (it reports there too), only to try */
static int iabs(int v) { return v < 0 ? -v : v; }
static void mouse_report(uint32_t i, const uint8_t *r, uint32_t len)
{
	static int32_t fx[CFG_TUH_HID], fy[CFG_TUH_HID];
	if (len < 3) return;
	int dx = (int8_t)r[1], dy = (int8_t)r[2], ax = iabs(dx), ay = iabs(dy);
	/* a hand moving straight: drop the one or two counts across, as the Mac firmware does */
	if (ax >= ay * 4 && ay <= 2) dy = 0; else if (ay >= ax * 4 && ax <= 2) dx = 0;
	fx[i] += dx * usb_mouse_gain_q8; fy[i] += dy * usb_mouse_gain_q8;
	int x = fx[i] / 256, y = fy[i] / 256;
	fx[i] -= x * 256; fy[i] -= y * 256;
	S.mouse++;
	input_mouse(SRC(i), x, y, r[0] & 7);	/* 1 left, 2 right, 4 middle, the same as the PC's; the wheel is ignored */
}
static void kbd_report(uint32_t i, const uint8_t *r, uint32_t len)
{
	uint8_t k[8] = { 0 };
	if (!len) return;
	memcpy(k, r, len > 8 ? 8 : len);
	S.kbd++;
	input_keys(SRC(i), k[0], k + 2);
}
static void report(uint32_t i, const uint8_t *r, uint32_t len)
{
	S.reports++;
	if (hid[i].own) { S.own++; if (!usb_own_keys) return; }
	if (hid[i].what & KBD) { kbd_report(i, r, len); return; }
	if (hid[i].what & MOUSE) { mouse_report(i, r, len); return; }
	/* no boot protocol: by the report's number, then taken as if it were a boot report (the Mac firmware's process_generic_report) */
	const tuh_hid_report_info_t *f = hid[i].info, *hit = NULL;
	if (!len) return;
	if (hid[i].n == 1 && !f->report_id) hit = f;
	else {
		for (uint32_t k = 0; k < hid[i].n; k++) if (f[k].report_id == r[0]) { hit = f + k; break; }
		r++; len--;
	}
	if (hit && hit->usage_page == HID_USAGE_PAGE_DESKTOP && hit->usage == HID_USAGE_DESKTOP_KEYBOARD) kbd_report(i, r, len);
	else if (hit && hit->usage_page == HID_USAGE_PAGE_DESKTOP && hit->usage == HID_USAGE_DESKTOP_MOUSE) mouse_report(i, r, len);
	else S.other++;
}

void tuh_hid_mount_cb(uint8_t addr, uint8_t i, const uint8_t *desc, uint16_t len)
{
	if (i >= CFG_TUH_HID) return;
	uint32_t p = tuh_hid_interface_protocol(addr, i);
	hcd_devtree_info_t d;
	hcd_devtree_get_info(addr, &d);
	memset(&hid[i], 0, sizeof hid[i]);
	hid[i].addr = addr; hid[i].inst = i; hid[i].lamps = 0xff;
	hid[i].own = d.hub_addr && d.hub_port == 4;
	hid[i].what = p == HID_ITF_PROTOCOL_KEYBOARD ? KBD : p == HID_ITF_PROTOCOL_MOUSE ? MOUSE : OTHER;
	if (hid[i].what == OTHER && desc) hid[i].n = tuh_hid_parse_report_descriptor(hid[i].info, MAX_REPORT, desc, len);
	if (addr <= CFG_TUH_DEVICE_MAX) S.dev[addr - 1].what |= hid[i].what | 0x80;
	tuh_hid_receive_report(addr, i);	/* if this fails: usb_hid_task() */
}
static void gone(uint32_t i)
{
	hid[i].addr = 0;
	input_gone(SRC(i));			/* keys and buttons that were down are let go */
}
void tuh_hid_umount_cb(uint8_t addr, uint8_t i)
{
	if (addr <= CFG_TUH_DEVICE_MAX && addr) S.dev[addr - 1].what &= ~(0x80u | KBD | MOUSE | OTHER);
	if (i < CFG_TUH_HID && hid[i].addr == addr) gone(i);
}
void usb_hid_gone(void) { for (uint32_t i = 0; i < CFG_TUH_HID; i++) if (hid[i].addr) gone(i); }
void tuh_hid_report_received_cb(uint8_t addr, uint8_t i, const uint8_t *r, uint16_t len)
{
	if (i < CFG_TUH_HID && hid[i].addr == addr) report(i, r, len);
	tuh_hid_receive_report(addr, i);
}

void usb_hid_task(void)
{
	static uint32_t n; static uint8_t lamps;
	uint32_t i = n++ % CFG_TUH_HID;
	if (!hid[i].addr) return;
	if (tuh_hid_mounted(hid[i].addr, i) && tuh_hid_receive_ready(hid[i].addr, i)) tuh_hid_receive_report(hid[i].addr, i);	/* nobody was asking */
	/* Num, Caps and Scroll Lock as the PC has them (its order: Scroll, Num, Caps). Not to the own keyboard: there this report sets the key light */
	uint32_t l = pc_leds(), h = (l >> 1 & 3) | (l & 1) << 2;
	if (!(hid[i].what & KBD) || hid[i].own || hid[i].lamps == h) return;
	lamps = h;
	if (tuh_hid_set_report(hid[i].addr, i, 0, HID_REPORT_TYPE_OUTPUT, &lamps, 1)) { hid[i].lamps = h; S.lamps++; }
}

static void idle_set(tuh_xfer_t *x) { usb_note(UL_CTRL, 0x10000u | x->result); }
/* A report as if it came from a device on the last interface. 4: keyboard, modifiers a, key b (0: all let go); 5: mouse, a = x | y << 8, b buttons; 6: that device is
 * pulled out;
 * 7: a real one: the built-in keyboard is to repeat its report every a x 4 ms even if nothing changes (0: only changes) */
void usb_hid_inject(int kind, int a, int b)
{
	const uint32_t i = CFG_TUH_HID - 1;
	uint8_t r[8] = { 0 };
	S.reports++;
	if (kind == 4) { r[0] = a; r[2] = b; kbd_report(i, r, 8); }
	else if (kind == 5) { r[0] = b; r[1] = a; r[2] = a >> 8; mouse_report(i, r, 4); }
	else if (kind == 6) input_gone(SRC(i));
	else if (kind == 7) for (uint32_t k = 0; k < CFG_TUH_HID; k++) {
		tuh_itf_info_t f;
		if (!hid[k].addr || !hid[k].own || !(hid[k].what & KBD) || !tuh_hid_itf_get_info(hid[k].addr, k, &f)) continue;
		tusb_control_request_t q = { .bmRequestType = 0x21, .bRequest = HID_REQ_CONTROL_SET_IDLE, .wValue = (uint16_t)(a << 8), .wIndex = f.desc.bInterfaceNumber };
		tuh_xfer_t x = { .daddr = hid[k].addr, .setup = &q, .complete_cb = idle_set };
		tuh_control_xfer(&x);
	}
}
