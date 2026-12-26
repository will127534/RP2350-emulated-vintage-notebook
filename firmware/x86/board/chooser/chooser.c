/* chooser.c: the Macintosh or the PC at power-on. README.md has the whole picture.
 * The boot ROM comes to chooser_entry() (the reset vector in the Mac's first sector points here).
 *  - A request in the watchdog's scratch registers: start that machine at once. Nothing on the chip has been touched since the reset, so the
 *    firmware finds what it finds after power-on.
 *  - None: look at the keyboard. M = Mac, P = PC held: that one at once. Else the menu, every time, with the Macintosh chosen: it starts after 5 s without a key. Then ask for that machine and reset the
 *    chip through the watchdog, which leads to the first case. */
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/flash.h"
#include "hardware/i2c.h"
#include "hardware/sync.h"
#include "hardware/vreg.h"
#include "hardware/watchdog.h"
#include "hardware/xip_cache.h"
#include "hardware/structs/powman.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/scb.h"
#include "rp2_psram.h"
#include "video.h"
#include "panel.h"
#include "dual.h"

#define INFO	((const struct dual_info *)INFO_AT)
#define LAST	((const uint32_t *)LAST_AT)

/* ---- starting a machine. Runs from flash, before .data and .bss exist as well: registers and the stack only */
static bool __force_inline info_ok(void)
{
	return INFO->magic == INFO_MAGIC && INFO->check == ~(INFO->magic ^ INFO->mac_reset ^ INFO->pc_at ^ INFO->pc_size);
}
static bool __force_inline pc_there(void)
{
	const uint32_t *v = (const uint32_t *)(XIP_BASE + INFO->pc_at);
	return info_ok() && v[0] >> 20 == 0x200 && v[1] >> 24 == 0x10 && (v[1] & 1);
}
static void __attribute__((noreturn)) __force_inline go(uint32_t sp, uint32_t pc, uint32_t vtor)
{
	scb_hw->vtor = vtor;
	__dsb(); __isb();
	__asm volatile ("msr msplim, %2\n msr msp, %0\n bx %1" :: "r" (sp), "r" (pc), "r" (0));
	__builtin_unreachable();
}
static void __attribute__((noreturn, noinline)) start(uint32_t m)
{
	const volatile uint32_t *v = (const volatile uint32_t *)XIP_BASE;
	if (m == M_PC && pc_there()) {
		/* The PC's image to 10000000. Each window is 4 MB; the fourth, 10C00000 to 10FFFFFF, holds this program and stays as it is (dual.py sees
		 * to it that the PC's image ends below). Reads past the image's room are bus errors. */
		uint32_t at = INFO->pc_at >> 12, n = INFO->pc_size >> 12;
		for (uint32_t i = 0; i < 3; i++) {
			uint32_t k = n > 1024 ? 1024 : n;
			qmi_hw->atrans[i] = k << QMI_ATRANS0_SIZE_LSB | (at + i * 1024) << QMI_ATRANS0_BASE_LSB;
			n -= k;
		}
		__dsb();
		(void)qmi_hw->atrans[2];
		/* the cache sits before the translation: what it holds of the Mac's sectors is wrong now (as xip_cache_invalidate_all(), which is in RAM) */
		for (uintptr_t a = XIP_CACHE_ADDRESS_SPACE_SIZE - XIP_CACHE_SIZE; a < XIP_CACHE_ADDRESS_SPACE_SIZE; a += XIP_CACHE_LINE_SIZE)
			*(volatile uint8_t *)(XIP_MAINTENANCE_BASE + a) = 0;
		__dsb(); __isb();
		go(v[0], v[1], XIP_BASE);
	}
	go(v[0], INFO->mac_reset, XIP_BASE);
}
void __attribute__((noreturn, used)) chooser_entry(void)
{
	uint32_t r = watchdog_hw->scratch[2], c = watchdog_hw->scratch[3];
	if ((r ^ c) == REQ_MAGIC && r <= M_PC) {
		watchdog_hw->scratch[2] = watchdog_hw->scratch[3] = 0;
		powman_hw->scratch[ST_TRIED] = 0;
		start(r);
	}
	extern const uint32_t __vectors[];
	go(__vectors[0], __vectors[1], (uintptr_t)__vectors);
}

/* ---- the last choice: words appended to one sector, erased when full (1,024 changes) */
static uint32_t last_n(void)
{
	uint32_t n = 0;
	while (n < 1024 && LAST[n] != ~0u) n++;
	return n;
}
static uint32_t last(void)
{
	uint32_t n = last_n();
	return n && (LAST[n - 1] ^ LAST_MARK) == M_MAC ? M_MAC : M_PC;
}
static void keep(uint32_t m)
{
	uint32_t n = last_n(), page[FLASH_PAGE_SIZE / 4];
	if (n && LAST[n - 1] == (LAST_MARK | m)) return;
	uint32_t s = save_and_disable_interrupts();
	if (n == 1024) { flash_range_erase(LAST_AT - XIP_BASE, FLASH_SECTOR_SIZE); n = 0; }
	memset(page, 0xff, sizeof page);
	page[n % 64] = LAST_MARK | m;
	flash_range_program(LAST_AT - XIP_BASE + n / 64 * FLASH_PAGE_SIZE, (const uint8_t *)page, FLASH_PAGE_SIZE);
	restore_interrupts(s);
}
static void __attribute__((noreturn)) reset_into(uint32_t req)
{
	powman_hw->scratch[ST_TRIED] = REQ_MAGIC ^ (req & 1);
	watchdog_hw->scratch[2] = req;
	watchdog_hw->scratch[3] = req ^ REQ_MAGIC;
	watchdog_reboot(0, 0, 0);
	for (;;) tight_loop_contents();
}

/* ---- the keyboard: its report over I2C (../../../pico-mac/src/kbd_i2c.c): count, ~count, modifiers, six keys, check */
#define KB_LEN 10
static bool kb_read(uint8_t *r)
{
	if (i2c_read_timeout_us(i2c0, 0x42, r, KB_LEN, false, 4000) != KB_LEN) return false;
	uint8_t x = 0x5a;
	for (int i = 0; i < KB_LEN - 1; i++) x ^= r[i];
	return (uint8_t)(r[0] ^ r[1]) == 0xff && x == r[KB_LEN - 1] && r[3] != 1;
}
#define K_M	0x10
#define K_P	0x13
#define K_1	0x1e
#define K_2	0x1f
#define K_ENTER	0x28
#define K_TAB	0x2b
#define K_SPACE	0x2c
#define K_RIGHT	0x4f
#define K_LEFT	0x50
#define K_DOWN	0x51
#define K_UP	0x52

/* ---- the menu */
static uint8_t frame[60000] __attribute__((aligned(4)));
#include "art.h"			/* the two pictures, one for each selection: mkart.py drew and packed them */
static void menu_draw(uint32_t sel)
{
	const uint8_t *p = sel == M_MAC ? art0 : art1;
	uint8_t *o = frame, *e = frame + sizeof frame;
	for (uint32_t n; (n = *p++) != 128 && o < e;) {		/* PackBits */
		if (n < 128) for (n++; n && o < e; n--) *o++ = *p++;
		else { for (n = 257 - n; n && o < e; n--) *o++ = *p; p++; }
	}
	panel_changed(0, 599);
}
/* As pcboot.c brings the panel up. While it is lit the slide switch is watched (panel_poll). Afterwards the panel is switched off by the driver's own
 * sequence, so that the chosen firmware finds it as after power-on. */
volatile uint32_t menu_test_key;	/* the probe writes a HID usage: as if it were pressed */
static uint32_t menu(uint32_t sel, uint32_t *why)
{
	vreg_set_voltage(VREG_VOLTAGE_1_20);
	sleep_ms(2);
	psram_prepare_flash_qmi_for_sys_clock(300000000u);
	set_sys_clock_khz(300000, true);
	panel_pins();
	i2c_init(i2c0, 100 * 1000);		/* its divider belongs to the clock before */
	menu_draw(sel);
	panel_start(frame);
	uint8_t r[KB_LEN], had[6] = { 0 };
	bool first = true, done = false;	/* the keys that are down already do not count */
	uint64_t end = time_us_64() + 5000000u;	/* five seconds, then the machine shown as chosen; after a key a minute */
	*why = WHY_MENU;
	for (uint32_t next = 0; !done;) {
		panel_poll();
		if (time_us_64() > end) { *why = WHY_MENU_TIME; break; }
		if ((int32_t)(time_us_32() - next) < 0) continue;
		next = time_us_32() + 10000;
		if (!kb_read(r)) { if (!menu_test_key) continue; memset(r, 0, sizeof r); }
		uint8_t test = menu_test_key;
		menu_test_key = 0;
		for (int i = 0; i < 7; i++) {
			uint8_t k = i < 6 ? r[3 + i] : test;
			if (!k || (i < 6 && (first || memchr(had, k, 6)))) continue;
			end = time_us_64() + 60000000u;
			switch (k) {
			case K_M: case K_1: sel = M_MAC; done = true; break;
			case K_P: case K_2: sel = M_PC; done = true; break;
			case K_ENTER: done = true; break;
			case K_UP: case K_LEFT: sel = M_MAC; menu_draw(sel); break;
			case K_DOWN: case K_RIGHT: sel = M_PC; menu_draw(sel); break;
			case K_TAB: case K_SPACE: sel ^= 1; menu_draw(sel); break;
			}
		}
		memcpy(had, r + 3, 6);
		first = false;
	}
	video_standby();
	sleep_ms(100);
	return sel;
}

#define WAIT_KB	700		/* ms: a keyboard that has not answered by then is not waited for */
#define WAIT_KEY 150		/* ms after its first answer: its scan, debouncing and report */
int main(void)
{
	uint32_t t0 = time_us_32(), r = watchdog_hw->scratch[2], c = watchdog_hw->scratch[3], tried = powman_hw->scratch[ST_TRIED] ^ REQ_MAGIC;
	watchdog_hw->scratch[2] = watchdog_hw->scratch[3] = 0;
	if ((r ^ c) == REQ_MAGIC && (r & ~(1u | REQ_BY_MENU)) == REQ_KEEP) {	/* asked for by a machine or by the menu: remember it */
		keep(r & 1);
		powman_hw->scratch[ST_KEYS] = (r & REQ_BY_MENU ? WHY_MENU : WHY_ASKED) << 16 | (r & 1) << 24;
		reset_into(r & 1);
	}
	powman_hw->scratch[ST_TRIED] = 0;
	if (tried <= M_PC) start(tried);		/* the request did not live through the reset: better a used chip than going round for ever */

	bool ask = (r ^ c) == REQ_MAGIC && r == REQ_MENU;
	i2c_init(i2c0, 100 * 1000);
	gpio_set_function(PICO_DEFAULT_I2C_SDA_PIN, GPIO_FUNC_I2C);
	gpio_set_function(PICO_DEFAULT_I2C_SCL_PIN, GPIO_FUNC_I2C);
	uint32_t m = last(), why = WHY_LAST, seen = 0xffff, key = 0, mod = 0;
	for (uint32_t ms; ms = (time_us_32() - t0) / 1000, !ask && ms < (seen == 0xffff ? WAIT_KB : seen + WAIT_KEY); sleep_ms(5)) {
		uint8_t b[KB_LEN];
		if (!kb_read(b)) continue;
		if (seen == 0xffff) seen = ms;
		mod = b[2];
		if ((key = b[3])) break;
	}
	powman_hw->scratch[ST_SEEN] = seen << 16 | ((time_us_32() - t0) / 1000 & 0xffff);
	powman_hw->scratch[ST_RUNS]++;
	if (ask) m = menu(M_MAC, &why);
	else if (key == K_M) { m = M_MAC; why = WHY_KEY; }
	else if (key == K_P) { m = M_PC; why = WHY_KEY; }
	else m = menu(M_MAC, &why);		/* always ask; 5 s without a key: the Macintosh */
	powman_hw->scratch[ST_KEYS] = key | mod << 8 | why << 16 | m << 24;
	if (why == WHY_KEY) keep(m);
	reset_into(why == WHY_MENU ? REQ_KEEP | REQ_BY_MENU | m : m);	/* the menu ran at 300 MHz: the flash is written after the reset, at the ordinary clock */
}
