/* usb_host.c: the USB host port: power, role, TinyUSB's rounds and what to do when it gets stuck. See usb.h.
 *
 * As the Mac firmware's main.c (usb_start_role, usb_host_path_set): the port is always a host here, USB_HOST_EN (GPIO3) switches the USB lines to the hub,
 * starts the 5 V boost and the port switches. New: TinyUSB waits up to half a second in the middle of its work when something is plugged in, and the panel
 * wants a picture every 32 ms. So it runs on a stack of its own, and a wait in it is a return to core 0's main loop. */
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "tusb.h"
#include "host/hcd.h"
#include "hw.h"
#include "usb.h"

struct usb_stat usb_stat;
#define S usb_stat
volatile uint32_t usb_want = 1;		/* the probe: 0 switches the host side and the port power off */
/* the probe, to try things without hands. kind 1: port power off for a ms behind TinyUSB's back; 2: switch off and on properly; 3: byte a to the notebook's own
 * keyboard (F0h: it restarts, as if pulled and plugged in); 4 - 7: usb_hid_inject(kind, a, b); 8: a times kind 1, 60 ms each, at places that move by b ms;
 * 9: a times, each time in the middle of a control request (where the Mac firmware died) */
volatile struct { uint32_t go; int32_t kind, a, b; } usb_test;

bool usb_hcd_watch(uint32_t limit_us);
uint32_t usbh_vnb_state(void);
void usbh_vnb_give_up(void);
bool hub_edpt_status_xfer(uint8_t dev_addr);
bool usbh_edpt_busy(uint8_t dev_addr, uint8_t ep_addr);

void usb_note(uint32_t what, uint32_t a)
{
	uint32_t i = S.n_log++ & 15;
	S.log[i].us = time_us_32(); S.log[i].what = what; S.log[i].a = a;
}
void __attribute__((noinline)) usb_assert(void) { S.asserts++; S.assert_pc = (uint32_t)(uintptr_t)__builtin_return_address(0); }

/* ---- the second stack */
#define STACK 384u				/* words; the most ever seen used: pc.py usb */
#define PAINT 0x55534221u
static uint32_t stack[STACK] __attribute__((aligned(8)));
static uint32_t *usb_sp, *main_sp;
#ifdef USB_SIM					/* test/sim.c on the Pi: a thread */
#define static_
void swap(uint32_t **save, uint32_t *to);
#else
#define static_ static
static void __attribute__((naked, noinline)) swap(uint32_t **save, uint32_t *to)
{
	__asm volatile ("push {r3-r11, lr}\n vpush {s16-s31}\n str sp, [r0]\n mov sp, r1\n vpop {s16-s31}\n pop {r3-r11, pc}\n");
}
#endif
static uint32_t wake_at; static bool asleep;
static void yield_us(uint32_t us)
{
	wake_at = time_us_32() + us; asleep = us != 0;
	swap(&usb_sp, main_sp);
}

/* ---- what TinyUSB asks for */
uint32_t tusb_time_millis_api(void) { return to_ms_since_boot(get_absolute_time()); }
static uint32_t power_at;			/* ms */
static uint32_t now_ms(void) { return tusb_time_millis_api(); }
void tusb_time_delay_ms_api(uint32_t ms)
{
	if (ms > 150 && now_ms() - power_at < 2500) ms = 150;	/* "until the plug sits": at the start nobody is plugging */
	yield_us(ms * 1000u);
}
static uint32_t event_at;
static volatile bool kick;			/* TinyUSB has something to do */
void tuh_event_hook_cb(uint8_t rhport, uint32_t id, bool in_isr)
{
	(void)rhport; (void)in_isr;
	kick = true;
	if (id == HCD_EVENT_DEVICE_ATTACH) { S.attaches++; event_at = now_ms(); usb_note(UL_ATTACH, 0); }
	else if (id == HCD_EVENT_DEVICE_REMOVE) { S.removes++; event_at = now_ms(); usb_note(UL_REMOVE, 0); }
}
#define HUB (CFG_TUH_DEVICE_MAX + 1)
void tuh_mount_cb(uint8_t a) { S.mounts++; event_at = now_ms(); usb_note(UL_MOUNT, a); }
void tuh_umount_cb(uint8_t a) { S.umounts++; usb_note(UL_UMOUNT, a); }

/* ---- power and role */
static uint32_t off_at;
static bool wait_off;				/* the port switches need 300 ms without USB_HOST_EN before it may come again (Mac: USB_HOST_PATH_MIN_OFF_MS) */
static void path(bool on)
{
	if (on) while (wait_off && now_ms() - off_at < 300) yield_us(5000);
	else if (S.power) { off_at = now_ms(); wait_off = true; }
	gpio_put(GPIO_USB_HOST_EN, on);
	S.power = on;
	if (on) power_at = event_at = now_ms();
}
static void host_on(void)
{
	path(true);
	tusb_rhport_init_t init = { .role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_AUTO };
	S.starts++; usb_note(UL_START, S.starts);
	if (tusb_init(0, &init)) S.role = 1;
}
static void host_off(void)
{
	if (S.role) tuh_deinit(0);
	S.role = 0;
	path(false);
	usb_hid_gone(); usb_disk_gone();	/* if TinyUSB has not said so for each device */
	memset((void *)S.dev, 0, sizeof S.dev);
	usb_note(UL_STOP, 0);
}
static bool want_again;
void usb_again(void) { want_again = true; }

bool usb_quiet(void)
{
	uint32_t t = now_ms();
	if (!usb_want) return true;
	if (!S.role) return false;
	if (!tuh_mounted(HUB)) return t - power_at > 1500;	/* no hub */
	return !(usbh_vnb_state() & 0xff) && t - event_at > 400;	/* a stick shows up within that time of its power */
}

/* ---- the watches. Each looks at a state that is normal for a moment and says so when it stays */
static void watch(void)
{
	static uint32_t enum_t, enum_what, hub_t, again_t, tries;
	uint32_t t = now_ms(), s = usbh_vnb_state();
	if (usb_hcd_watch(800000)) { S.w_ctrl++; usb_note(UL_CTRL, s); }
	/* looking at a device: 8 s at most (a stick that is not ready is asked again and again) */
	if (!(s & 0xff) || (s >> 16) != enum_what) { enum_t = t; enum_what = s >> 16; }
	else if (t - enum_t > 8000) { S.w_enum++; usb_note(UL_ENUM, s >> 16); enum_t = t; usbh_vnb_give_up(); }
	/* the hub: when nothing else is going on, somebody must be waiting for its next word */
	if ((s & 0xff) || !tuh_mounted(HUB) || usbh_edpt_busy(HUB, 0x81)) hub_t = t;
	else if (t - hub_t > 1000) { S.w_hub++; usb_note(UL_HUB, 0); hub_t = t; hub_edpt_status_xfer(HUB); }
	/* no hub at all, although it is soldered in: start again, less and less often */
	if (tuh_mounted(HUB)) { tries = 0; again_t = t; }
	else if (t - again_t > (4000u << (tries > 5 ? 5 : tries))) { tries++; again_t = t; want_again = true; }
}
static void look(void)				/* for pc.py: who is there */
{
	for (uint32_t a = 1; a <= HUB; a++) {
		uint16_t v = 0, p = 0;
		if (!tuh_mounted(a)) { S.dev[a - 1].id = S.dev[a - 1].where = 0; if (a == HUB) S.dev[a - 1].what = 0; continue; }
		tuh_vid_pid_get(a, &v, &p);
		hcd_devtree_info_t d;
		hcd_devtree_get_info(a, &d);
		S.dev[a - 1].id = (uint32_t)v << 16 | p;
		S.dev[a - 1].where = (uint32_t)d.hub_addr << 16 | (uint32_t)d.hub_port << 8 | d.speed;
		if (a == HUB) S.dev[a - 1].what = 0x80;
	}
}
static void drop(uint32_t ms) { gpio_put(GPIO_USB_HOST_EN, 0); yield_us(ms * 1000u); gpio_put(GPIO_USB_HOST_EN, 1); }
extern volatile uint32_t kbd_i2c_send;
static void test(void)
{
	static uint32_t left, step, next, mid, seen;
	if (left && (int32_t)(now_ms() - next) >= 0) { left--; drop(60); next = now_ms() + 200 + (step = (step + usb_test.b) % 1500); }
	if (mid && (usbh_vnb_state() >> 8 & 0xff) && now_ms() - power_at > 1000 && ++seen > mid * 7 % 60) {	/* the first, the eighth ... request seen after the last cut */
		mid--; seen = 0; busy_wait_us_32(step = (step + 13) % 97); drop(60);
	}
	if (!usb_test.go) return;
	int a = usb_test.a, b = usb_test.b;
	switch (usb_test.kind) {
	case 1: drop(a); break;
	case 2: want_again = true; break;
	case 3: kbd_i2c_send = 0x100u | (a & 0xff); break;
	case 8: left = a; step = 0; next = now_ms(); break;
	case 9: mid = a; break;
	default: usb_hid_inject(usb_test.kind, a, b);
	}
	usb_test.go = 0;
}

static void round_(void)
{
	S.id = gpio_get(GPIO_USB_ID);
	if (want_again) { want_again = false; if (S.role) { S.again++; host_off(); } }
	if (!usb_want != !S.role) { if (usb_want) host_on(); else host_off(); }
	if (S.role) { tuh_task(); watch(); look(); }
	usb_hid_task();
	test();
}
void usb_pause(void) { yield_us(0); round_(); }
static_ void usb_main(void)
{
	for (;;) { round_(); usb_disk_task(); yield_us(0); }
}

void usb_start(bool cold)
{
	for (uint32_t i = 0; i < STACK; i++) stack[i] = PAINT;
	usb_sp = stack + STACK - 26;		/* 16 VFP registers, r3 - r11, and where to go */
	memset(usb_sp, 0, 26 * 4);
	usb_sp[25] = (uint32_t)(uintptr_t)usb_main;
	wait_off = !cold; off_at = now_ms();
}
/* TinyUSB is in flash, and each look at it pushes some of the PC's memory out of the cache the two share (1.7 % of a Windows start when it ran every
 * round of the main loop). So: when there is an event or a request, else every 10 ms */
void __not_in_flash_func(usb_poll)(void)
{
	static uint32_t last;
	uint32_t t = time_us_32();
	if (asleep) { if ((int32_t)(t - wake_at) < 0) return; }
	else if (!kick && !usb_disk_asked() && t - last < 10000) return;
	last = t; kick = false;
	swap(&main_sp, usb_sp);
	t = time_us_32() - t;
	if (t > S.max_us) S.max_us = t;
	static uint32_t n;
	if (!(++n & 127)) { uint32_t i = 0; while (i < STACK && stack[i] == PAINT) i++; S.stack_free = i * 4; }
}
