/* pcboot.c: the whole PC (CPU core, x86/pc, x86/vga) on the notebook's RP2350B, picture drawn into an 800 x 600 x 1 bit buffer in RAM
 * and shown on the panel (PANEL=1, panel/). The floppy comes from flash. Drive C: is PC/WIN31.HDD on the SD card (sd/); without a card it comes from flash, and writes go to PSRAM and are lost. Driven and read through the debug probe (pc.py): the
 * probe writes `P' and P.go; the firmware fills `D' and the log. The machine runs on core 1, core 0 draws and feeds the panel.
 * AUTOWIN=1: after power-on it types "win /3" at the prompt by itself, unless a key is pressed before, and goes on until the probe says `go'. */
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/xip_ctrl.h"
#include "hardware/structs/busctrl.h"
#include "hardware/structs/m33.h"
#include "hardware/structs/powman.h"
#include "chooser/dual.h"
#include "hardware/xip_cache.h"
#include "hardware/sync.h"
#include "rp2_psram.h"
#include "i386.h"
#include "vnbpc.h"
#include "video_vnb.h"
#if PANEL
#include "panel.h"
#endif
#if GREY
#include "grey.h"		/* colour pictures as the panel's own grey levels */
#else
#define grey_release()
#define grey_free()
#endif

#if INPUT
#include "input.h"
#define KEY_PRESSED (input_stat.makes != 0)
#else
#define input_feed()
#define KEY_PRESSED 0
#endif
#if SDDISK
#include "sd/pcdisk.h"		/* drive C: on the SD card */
static uint32_t sd_sectors;	/* 0: the disk in flash */
#endif

#if SOUND
#include "audio_pc.h"
#endif
#if USBHOST
#include "usb.h"
#endif
#if NET
#include "net.h"
#endif
#if APM
#include "apm_board.h"
#endif

#define GUEST	 ((uint8_t *)0x11000000)
#define GUEST_SZ (8u << 20)
#define VRAM_PS	 ((uint8_t *)0x11800000)	/* 256 KB */
#define OVL_TAB	 ((uint32_t *)0x11880000)	/* 16384 words: sector number + 1 */
#define OVL_DATA ((uint8_t *)0x11900000)
#define OVL_N	 16384u
#define OVL_MAX	 14336u				/* 7 MB */

extern const uint8_t vgabios[], vgabios_end[], fdd_img[], fdd_end[];
extern const uint32_t hd_map[];		/* {sectors of the disk, n, n sector numbers going up}, then at hd_data the n sectors */
extern const uint8_t hd_data[];

#define STEPS 8
struct {
	volatile uint32_t go;		/* the probe sets 1; back to 0 when the machine has been started */
	uint32_t hd;			/* 0 floppy, 1 hard disk */
	uint32_t vram_ram;		/* video memory in on-chip RAM */
	uint32_t render;		/* 0 never, 1 on the machine's core, 2 on core 0 */
	uint32_t slice;			/* instructions a slice */
	uint32_t fast;			/* 1: long copies and fills in the PSRAM go past the cache in bursts of 256 bytes (membench.c) */
	uint32_t run_us;		/* after the last step: how long to go on; 0: until the next go */
	struct { char until[24]; char type[40]; } step[STEPS];	/* wait for the text on the text screen, then type */
#if AUTOWIN
} P = { 1, 1, 1, PANEL ? 2 : 1, 512, 1, 0, { { "C:\\>", "win /3\n" } } };
#define AUTO_WAIT 3000000u		/* the prompt stands this long before the first run types */
#else
} P = { 1, 1, 1, PANEL ? 2 : 1, 512, 0, 15000000, { { "C:\\>", "win /s\n" } } };
#define AUTO_WAIT 0u
#endif
struct {
	volatile uint32_t magic, runs, state;	/* state: 1 running, 2 finished */
	uint32_t us, insn, step, n_ev, missing, ovl_used, sys_hz, m1;
	uint32_t pad;
	uint64_t c_step, c_draw, c_disk, c_all, stall, hit, acc;
	uint32_t draws, drawn, maxdraw;
	pc_counters n;
	uint32_t miss_lba[8];
} D __attribute__((aligned(16)));
/* log: kind 1 = text seen, 2 = typed, 3 = picture changed (first change after 100 ms of quiet), 4 = last change before that, 5 = video mode */
struct ev { uint32_t kind, us, insn, c_step_k, c_draw_k, sectors, stall_k, arg; } ev[256];
uint8_t frame[60000] __attribute__((aligned(4)));
#ifndef NO_VRAM_RAM
static uint8_t vram_buf[256 << 10] __attribute__((aligned(4)));
#else
#define vram_buf VRAM_PS
#endif
uint8_t flat_buf[65536] __attribute__((aligned(4)));	/* ../vga/README.md, "The flat path": Windows' screen as plain memory in on-chip RAM */
volatile uint32_t flat_off;	/* the probe sets 1 before `go': without it, to compare */
char text[80 * 25 + 1];
static uint8_t *vram;
static vnbvga_t V;
static pc_config cfg;
static uint64_t t0;
static uint32_t next_ovl;
volatile uint32_t ovl_keep;	/* the probe sets 1 before `go': the disk stays as it was written (audio/ovl.py puts changed sectors there) */

static inline uint32_t cyc(void) { return m33_hw->dwt_cyccnt; }
static uint64_t __not_in_flash_func(clock_us)(void) { return time_us_64() - t0; }

void __real_cpui386_step(CPUI386 *cpu, int n);
void __not_in_flash_func(__wrap_cpui386_step)(CPUI386 *cpu, int n)
{
	busctrl_hw->counter[0].value = busctrl_hw->counter[1].value = 0;
	xip_ctrl_hw->ctr_hit = 0; xip_ctrl_hw->ctr_acc = 0;
	uint32_t t = cyc();
	__real_cpui386_step(cpu, n);
	D.c_step += cyc() - t;
	D.stall += busctrl_hw->counter[0].value + busctrl_hw->counter[1].value;
	D.hit += xip_ctrl_hw->ctr_hit; D.acc += xip_ctrl_hw->ctr_acc;
}

/* The flat path's 64 KB copies, counted and timed (pc.py stat): the last one and the longest, in cycles */
struct { volatile uint32_t in, out, in_cyc, in_max, out_cyc, out_max; } flat_stat;
void __real_vnbvga_flat_enter(vnbvga_t *v);
void __real_vnbvga_out(vnbvga_t *v, uint16_t port, uint8_t val);
void __real_vnbvga_vbe_out(vnbvga_t *v, uint16_t port, uint16_t val);
void __wrap_vnbvga_flat_enter(vnbvga_t *v)
{
	uint32_t t = cyc();
	__real_vnbvga_flat_enter(v);
	if (!v->flat_on) return;
	flat_stat.in++; flat_stat.in_cyc = t = cyc() - t;
	if (t > flat_stat.in_max) flat_stat.in_max = t;
}
static void left(uint32_t t)
{
	flat_stat.out++; flat_stat.out_cyc = t;
	if (t > flat_stat.out_max) flat_stat.out_max = t;
}
void __not_in_flash_func(__wrap_vnbvga_out)(vnbvga_t *v, uint16_t port, uint8_t val)
{
	if (!v->flat_on) { __real_vnbvga_out(v, port, val); return; }
	uint32_t t = cyc();
	__real_vnbvga_out(v, port, val);
	if (!v->flat_on) left(cyc() - t);
}
void __wrap_vnbvga_vbe_out(vnbvga_t *v, uint16_t port, uint16_t val)
{
	uint32_t t = cyc(), on = v->flat_on;
	__real_vnbvga_vbe_out(v, port, val);
	if (on && !v->flat_on) left(cyc() - t);
}

/* memmove and memset as the core's REP MOVS and REP STOSB call them, for the PSRAM: read 256 bytes, drop the target's cache lines, write
 * past the cache. Right for d below s, or not overlapping; everything else goes to the C library. */
void *__real_memmove(void *d, const void *s, size_t n);
void *__real_memset(void *d, int c, size_t n);
static uint32_t burst[2][64];
static inline void out256(uint8_t *d, const uint32_t *b)
{
	for (uintptr_t a = (uintptr_t)d + 0x08000002, e = a + 256; a < e; a += 8) *(volatile uint8_t *)a = 0;	/* invalidate by address */
	__dsb();
	volatile uint32_t *u = (volatile uint32_t *)((uintptr_t)d + 0x04000000);
	for (int i = 0; i < 64; i += 4) { uint32_t p = b[i], q = b[i + 1], r = b[i + 2], t = b[i + 3]; u[i] = p; u[i + 1] = q; u[i + 2] = r; u[i + 3] = t; }
}
#define PSRAM_(p) ((uintptr_t)(p) >> 23 == 0x11000000 >> 23)	/* the guest's 8 MB only: the other core reads the video memory behind them, and could
				 * bring an old line back into the cache between the invalidation and the write */
void *__not_in_flash_func(__wrap_memmove)(void *d0, const void *s0, size_t n)
{
	uint8_t *d = d0; const uint8_t *s = s0;
	if (!P.fast || n < 264 || !PSRAM_(d) || (d > s && d < s + n)) return __real_memmove(d0, s0, n);
	uint32_t *b = burst[get_core_num()];
	for (; (uintptr_t)d & 7; n--) *d++ = *s++;
	for (; n >= 256; n -= 256, d += 256, s += 256) {
		for (int i = 0; i < 64; i++) memcpy(&b[i], s + 4 * i, 4);
		out256(d, b);
	}
	while (n--) *d++ = *s++;
	return d0;
}
void *__not_in_flash_func(__wrap_memset)(void *d0, int c, size_t n)
{
	uint8_t *d = d0;
	if (!P.fast || n < 264 || !PSRAM_(d)) return __real_memset(d0, c, n);
	uint32_t *b = burst[get_core_num()];
	for (int i = 0; i < 64; i++) b[i] = (uint8_t)c * 0x01010101u;
	for (; (uintptr_t)d & 7; n--) *d++ = c;
	for (; n >= 256; n -= 256, d += 256) out256(d, b);
	while (n--) *d++ = c;
	return d0;
}

static void __not_in_flash_func(from_flash)(uint8_t *d, const uint8_t *s)	/* one sector, past the cache */
{
	const volatile uint32_t *f = (const volatile uint32_t *)((uintptr_t)s - 0x10000000 + 0x14000000);
	for (int i = 0; i < 128; i++, d += 4) { uint32_t v = f[i]; memcpy(d, &v, 4); }
}
static uint32_t slot(uint32_t lba)
{
	uint32_t i = (lba * 2654435761u) >> 18;
	while (OVL_TAB[i] && OVL_TAB[i] != lba + 1) i = (i + 1) & (OVL_N - 1);
	return i;
}
static int disk_io(int u, uint32_t lba, uint32_t n, uint8_t *b, int write)
{
	uint32_t t = cyc();
	int r = 0;
#if SDDISK
	if (u == PC_HD0 && sd_sectors) { r = pcdisk_io(lba, n, b, write); D.c_disk += cyc() - t; return r; }
#endif
#if USBHOST
	if (u == PC_HD1) { r = usb_disk_io(lba, n, b, write); D.c_disk += cyc() - t; return r; }
#endif
	for (; n; n--, lba++, b += 512) {
		if (u == PC_FD0) { if (write) { r = 1; break; } from_flash(b, fdd_img + lba * 512); continue; }
		uint32_t i = slot(lba);
		if (write) {
			if (!OVL_TAB[i]) {
				if (next_ovl == OVL_MAX) { r = 1; break; }
				OVL_TAB[i] = lba + 1; OVL_TAB[OVL_N + i] = next_ovl++;
				D.ovl_used = next_ovl;
			}
			memcpy(OVL_DATA + OVL_TAB[OVL_N + i] * 512, b, 512);
		} else if (OVL_TAB[i]) memcpy(b, OVL_DATA + OVL_TAB[OVL_N + i] * 512, 512);
		else {
			uint32_t lo = 0, hi = hd_map[1];
			while (lo < hi) { uint32_t m = (lo + hi) / 2; if (hd_map[2 + m] < lba) lo = m + 1; else hi = m; }
			if (lo < hd_map[1] && hd_map[2 + lo] == lba) from_flash(b, hd_data + lo * 512);
			else memset(b, 0, 512);		/* only the sectors that are not all zero are in flash */
		}
	}
	D.c_disk += cyc() - t;
	return r;
}
#if USBHOST
static uint32_t disk_size(int u, uint32_t n) { return u == PC_HD1 && P.hd ? usb_disk_boot() : n; }
#endif
static void log_ev(uint32_t kind, uint32_t us, uint32_t insn, uint32_t arg)
{
	if (D.n_ev < 256) ev[D.n_ev++] = (struct ev){ kind, us, insn, D.c_step / 1000, D.c_draw / 1000, pc_get_counters()->sectors_read, D.stall / 1000, arg };
}
static uint32_t last_us, last_insn; static bool quiet = true;
static void draw(void)
{
	uint32_t t = cyc();
#if GREY
	int r;
	if (P.render != 2 || !grey_turn(&V, &r))
		r = cfg.video.draw(cfg.video.ctx, 0);
#else
	int r = cfg.video.draw(cfg.video.ctx, 0);
#endif
	t = cyc() - t;
	D.c_draw += t; D.draws++;
	if (t > D.maxdraw) D.maxdraw = t;
	uint32_t us = clock_us(), in = pc_cycles();
#if PANEL
	if (r) panel_changed(V.changed_y0, V.changed_y1);
#endif
	if (r) {
		D.drawn++;
		if (quiet) { if (last_us) log_ev(4, last_us, last_insn, 0); log_ev(3, us, in, (uint16_t)V.changed_y0 | (uint32_t)V.changed_y1 << 16); quiet = false; }
		last_us = us; last_insn = in;
	} else if (us - last_us > 100000) quiet = true;
}
static bool seen(const char *what)
{
	int start = GUEST[0x44e] | GUEST[0x44f] << 8;
	for (int i = 0; i < 2000; i++) {
		uint8_t ch = vram[((start / 2 + i) * 4) & 0x3ffff];
		text[i] = ch >= 32 && ch < 127 ? ch : ch ? '#' : ' ';
	}
	return strstr(text, what) != NULL;
}
static int sc_of(int c)
{
	static const char plain[] = "\x1b" "1234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./";
	static const char shift[] = "\x1b" "!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
	if (c == ' ') return 0x39;
	for (int i = 0; i < 53; i++) {
		if (plain[i] && plain[i] == c) return i + 1;
		if (shift[i] && shift[i] == c) return (i + 1) | 0x100;
	}
	return 0;
}
static volatile uint32_t rendering, drawing;	/* core 0 may draw; it is drawing */
static void one(void)
{
	static uint32_t last_draw; static uint8_t mode;
	input_feed();
#if SDDISK
	pcdisk_poll();
#endif
	uint32_t idle = pc_run(P.slice);
#if APM
	if (idle) apm_board_rest(idle);
#else
	if (idle) busy_wait_us_32(idle > 200 ? 200 : idle);
#endif
	uint32_t us = clock_us();
	if (P.render == 1 && us - last_draw > 16667) { last_draw = us; draw(); }
	if (GUEST[0x449] != mode) { mode = GUEST[0x449]; log_ev(5, us, pc_cycles(), mode); }
}
static void run_for(uint32_t us) { uint64_t e = clock_us() + us; while (clock_us() < e) one(); }
static void machine(void)
{
	m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
	m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
	busctrl_hw->counter[0].sel = 0x3d; busctrl_hw->counter[1].sel = 0x39;
	busctrl_hw->perfctr_en = 1;
	for (;;) {
		while (!P.go) {}
		P.go = 0;
#if PANEL
		{	/* the start-up screen is for the eye: not before the panel shows pictures (its start takes a few tenths of a second; at most 2 s) */
			extern volatile uint32_t debug_video_init_stage;
			for (uint32_t t0 = time_us_32(); debug_video_init_stage != 12 && time_us_32() - t0 < 2000000u;) busy_wait_us_32(1000);
		}
#endif
		uint32_t runs = D.runs, hz = clock_get_hz(clk_sys);
		memset(&D, 0, sizeof D); memset(&flat_stat, 0, sizeof flat_stat); memset(ev, 0, sizeof ev);
		D.runs = runs + 1; D.sys_hz = hz; D.m1 = qmi_hw->m[1].timing; D.magic = 0x33434250; D.state = 1;
		last_us = 0; quiet = true; if (!ovl_keep) next_ovl = 0;
		vram = P.vram_ram ? vram_buf : VRAM_PS;
		grey_release();
		for (uint32_t i = 0; i < GUEST_SZ / 4; i++) ((uint32_t *)GUEST)[i] = 0;
		for (uint32_t i = 0; i < 2 * OVL_N && !ovl_keep; i++) OVL_TAB[i] = 0;
		memset(vram, 0, 256 << 10); memset(frame, 0, sizeof frame); memset(&V, 0, sizeof V);
		cfg = (pc_config){ .mem = GUEST, .mem_size = GUEST_SZ, .vga_rom = vgabios, .vga_rom_size = vgabios_end - vgabios, .cpu_gen = 3,
			.now_us = clock_us, .rtc_secs = 1482483600u, .disk_io = disk_io, .boot_hd_first = P.hd };
		if (P.hd) cfg.disk_sectors[PC_HD0] = hd_map[0];
		else { cfg.disk_sectors[PC_FD0] = (fdd_end - fdd_img) / 512; cfg.disk_readonly[PC_FD0] = 1; }
#if FPU
		cfg.fpu = 1;
#endif
		cfg.post_screen = 2;	/* the start-up screen with its memory count, every time: written at once nobody could read it. A key ends its waits */
#if USBHOST
		cfg.disk_size = disk_size;
#endif
		video_vnb_init(&cfg.video, &V, vram, 256 << 10, frame, 800, 600, 100, NULL);
		if (!flat_off) video_vnb_flat(flat_buf);
#if PANEL
		V.opt |= VNB_BLACK_IS_1 | (PANEL_DOS_BLACK_ON_WHITE ? VNB_TEXT_NEGATIVE : 0);
		V.opt |= VNB_ENLARGE;		/* a two-colour 640 x 480 picture (MicroWeb, DOS graphics) fills the 800 x 600 panel */
		panel_changed(0, 599);
#endif
#if SDDISK
		pcdisk_screen(vgabios, vgabios_end - vgabios);
		sd_sectors = P.hd ? pcdisk_start(hd_map, hd_data, OVL_DATA + 0x04000000, OVL_MAX * 512) : 0;	/* past the cache; the writes' place, not needed then */
		if (sd_sectors) cfg.disk_sectors[PC_HD0] = sd_sectors; else if (P.hd) pcdisk_notice();
		memset(frame, 0, sizeof frame);
#if PANEL
		panel_changed(0, 599);
#endif
#endif
		t0 = time_us_64();
		if (pc_cpu()) cpui386_delete(pc_cpu());	/* the last run's: the heap holds one */
		pc_init(&cfg);
		uint32_t t = cyc();
		uint64_t end = 0;
		grey_free();
		rendering = P.render == 2;
		for (;;) {
			run_for(5000);
			D.c_all += cyc() - t; t = cyc();
			D.us = clock_us(); D.insn = pc_cycles(); D.n = *pc_get_counters();
			static uint8_t tick;
			if (!++tick) seen("");		/* for pc.py text, about every second */
			if (D.runs == 1 && AUTO_WAIT && !D.step && KEY_PRESSED) D.step = STEPS;	/* somebody is there: nothing types by itself */
			if (D.step < STEPS && P.step[D.step].until[0]) {
				if (!seen(P.step[D.step].until)) { if (P.go || (P.run_us && clock_us() > 100000000)) break; continue; }
				if (D.runs == 1) {
					for (uint32_t w = 0; w < AUTO_WAIT && !KEY_PRESSED; w += 50000) run_for(50000);
					if (AUTO_WAIT && KEY_PRESSED) continue;
				}
				log_ev(1, clock_us(), pc_cycles(), D.step);
				for (const char *k = P.step[D.step].type; *k; k++) {
					int sc = sc_of(*k);
					if (sc & 0x100) { pc_key(0x2a, 1); run_for(20000); }
					pc_key(sc & 0xff, 1); run_for(20000); pc_key(sc & 0xff, 0); run_for(20000);
					if (sc & 0x100) { pc_key(0x2a, 0); run_for(20000); }
				}
				log_ev(2, clock_us(), pc_cycles(), D.step);
				D.step++;
				end = clock_us() + P.run_us;
			} else if (P.go || (P.run_us && clock_us() >= end)) break;
		}
		seen("");
		if (last_us) log_ev(4, last_us, last_insn, 1);
		rendering = 0;
		__dmb();
		while (drawing) {}
		xip_cache_clean_all();
		D.state = 2;
	}
}

static uint32_t stack1[4096];
/* render = 2: the picture on this core, once for each picture the panel takes (30.8 a second), without the panel 60 times a second */
static void __not_in_flash_func(core0_loop)(void)
{
	uint32_t t = time_us_32();
	for (;;) {
#if PANEL
#if INPUT
		input_poll();
#if USBHOST
		usb_poll();
#endif
#endif
#if SOUND
		audio_poll();
#endif
#if NET
		net_poll();
#endif
#if APM
		apm_board_poll();
#endif
		if (panel_poll() || time_us_32() - t > 40000) {	/* 40 ms: no picture went out (panel held, or late for one) */
#else
		if (time_us_32() - t >= 16667) {
#endif
			t = time_us_32();
			drawing = 1;
			__dmb();
			if (rendering) draw();
			drawing = 0;
		}
#if PANEL
		for (uint32_t w = time_us_32(); time_us_32() - w < 250;) tight_loop_contents();	/* as the Mac firmware's core0_rest() */
#endif
	}
}
volatile uint32_t boot_info[2];		/* why the chip started (POWMAN CHIP_RESET), and how many times since it had power */
int main(void)
{
	boot_info[0] = powman_hw->chip_reset;
	boot_info[1] = powman_hw->scratch[0] = powman_hw->scratch[0] + 1u;
	vreg_set_voltage(VREG_VOLTAGE_1_20);
	sleep_ms(2);
	psram_prepare_flash_qmi_for_sys_clock(300000000u);
	set_sys_clock_khz(300000, true);
#if PANEL
	panel_pins();
#if INPUT
	input_start();
#if USBHOST
	usb_start(boot_info[1] == 1 && boot_info[0] >> 16 & 1);	/* not after the Mac, which has the port on */
#endif
#endif
#if NET
	net_start();
#endif
#endif
	if (psram_init(0) != 16u << 20) { D.magic = 0xdead0001; for (;;) {} }
	m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
	m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
#if SOUND
	audio_start();
#endif
#if PANEL
	panel_start(frame);
#if GREY
	grey_font(vgabios, vgabios_end - vgabios);
#endif
#endif
	multicore_launch_core1_with_stack(machine, stack1, sizeof stack1);
	core0_loop();
}
