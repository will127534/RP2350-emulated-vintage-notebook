/* apm_board.h: the board's side of the APM BIOS (../pc/apm.h): the machine's core sleeps while the PC rests, and the PC hears how the battery is */
#ifndef APM_BOARD_H
#define APM_BOARD_H
#include <stdint.h>
/* The machine's core, in place of a busy wait: sleeps (WFE) until `us' have gone, or an interrupt of this core, or core 0 has something for the PC */
void apm_board_rest(uint32_t us);
/* Core 0, once a round of its loop: wakes the machine's core when keys, mouse or COM1 have something for it; the battery once a second */
void apm_board_poll(void);
extern struct apm_board_stat {
	uint32_t sleeps, by_timer, wakes;	/* times gone to sleep, of them ended by the time asked for; wake-ups sent by core 0 */
	uint32_t ms, us;			/* asleep, together */
	uint32_t longest;			/* us */
	uint32_t cell[2], percent;		/* as told to the PC: cells in 10 mV, 0 = none; percent, FFFFFFFFh = not known */
} apm_board_stat;
extern volatile uint32_t apm_board_spin;	/* the probe sets 1: busy waits of at most 200 us as without APM, to compare the current */
extern volatile uint32_t apm_board_test;	/* the probe: 100h | percent instead of the battery's, | 200h = on mains, | 400h = charging */
#endif
