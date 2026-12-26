/* apm_board.c: see apm_board.h */
#include "pico/stdlib.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/timer.h"
#include "apm.h"
#include "apm_board.h"
#if PANEL
#include "power_monitor.h"
#endif
#if INPUT
#include "input.h"
#endif
#if NET
#include "net.h"
#endif

struct apm_board_stat apm_board_stat;
volatile uint32_t apm_board_spin, apm_board_test;
#define S apm_board_stat

/* Alarm 0 of TIMER1 (the SDK uses TIMER0) ends the sleep without an interrupt routine: its interrupt stays switched off in this core's NVIC, and
 * SEVONPEND makes a pending one an event for WFE. An event that comes before the WFE is remembered by the core, so none is lost;
 * one too many only makes the caller look once more. */
void __not_in_flash_func(apm_board_rest)(uint32_t us)
{
	if (apm_board_spin) { busy_wait_us_32(us > 200 ? 200 : us); return; }
	if (us < 3) return;
	uint32_t t = timer1_hw->timerawl;
	scb_hw->scr |= M33_SCR_SEVONPEND_BITS;
	timer1_hw->inte |= 1u;
	timer1_hw->armed = 1u;				/* the last one, if it did not run out */
	timer1_hw->intr = 1u;
	__dsb();
	*(volatile uint32_t *)(PPB_BASE + M33_NVIC_ICPR0_OFFSET + 4 * (TIMER1_IRQ_0 / 32)) = 1u << (TIMER1_IRQ_0 % 32);
	timer1_hw->alarm[0] = t + us;
	__dsb();
	if (timer1_hw->timerawl - t < us - 1) __wfe();	/* else it may have been set too late to come */
	t = timer1_hw->timerawl - t;
	S.sleeps++;
	if (t >= us) S.by_timer++;
	if (t > S.longest) S.longest = t;
	S.us += t;
	while (S.us >= 1000) { S.us -= 1000; S.ms++; }
}

#if PANEL
/* A lithium cell's charge from its voltage: only an estimate, too low while much current is drawn, too high while it is charged. The steps between are those of the
 * battery sign in the Mac's menu bar (menubar_battery.c): 4.00, 3.85, 3.72 and 3.60 V are the middles between its five pictures. */
static int percent_of(uint32_t v)
{
	static const uint16_t c[][2] = { { 300, 0 }, { 350, 5 }, { 360, 12 }, { 372, 37 }, { 385, 62 }, { 400, 87 }, { 412, 100 } };
	if (v <= c[0][0]) return 0;
	for (unsigned i = 1; i < count_of(c); i++)
		if (v < c[i][0]) return c[i - 1][1] + (int)(v - c[i - 1][0]) * (c[i][1] - c[i - 1][1]) / (c[i][0] - c[i - 1][0]);
	return 100;
}
static void battery(void)
{
	uint32_t n = 0, sum = 0, t = apm_board_test;
	if (t & 0x100) { S.percent = t & 0x7f; pc_power(t & 0x7f, t >> 9 & 1, t >> 10 & 1, -1); return; }
	for (int i = 0; i < 2; i++) if ((S.cell[i] = power_monitor_cell_shown(i))) { n++; sum += percent_of(S.cell[i]); }
	S.percent = n ? sum / n : ~0u;
	/* Nothing on the board tells whether the charger is plugged in. "Not known" would make Windows grey its whole meter, so it is always "on battery". */
	pc_power(n ? (int)(sum / n) : -1, n ? 0 : -1, 0, -1);
}
#endif

void __not_in_flash_func(apm_board_poll)(void)
{
	bool w = false;
#if INPUT
	w |= input_waiting();
#endif
#if NET
	w |= net_waiting();
#endif
	if (w) { S.wakes++; __sev(); }
#if PANEL
	static uint32_t last;
	uint32_t t = time_us_32();
	if (t - last > 1000000u) { last = t; battery(); }
#endif
}
