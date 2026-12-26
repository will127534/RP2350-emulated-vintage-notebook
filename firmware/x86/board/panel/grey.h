/* grey.h: what pcboot.c calls of grey_panel.inc and what the probe reads (pc.py ram grey) */
#ifndef GREY_H
#define GREY_H
#include <stdint.h>
struct vnbvga;
/* On core 0, before each picture is drawn: 1: the picture is no business of the 1-bit renderer now (shown in grey, a test pattern is up, or the panel is
 * being switched); *drew: something new was made. frame: the 1-bit picture's memory, which holds half of a grey one meanwhile. */
int grey_turn(struct vnbvga *v, int *drew);
/* On the machine's core, before it writes the frame itself (start of a run): back to 1 bit, and waits until that is so. grey_free(): over */
void grey_release(void);
void grey_free(void);
void grey_font(const uint8_t *rom, uint32_t size);	/* VGA BIOS, for the letters in the test patterns */

struct grey_stat {			/* pc.py: F in greystat.py, the same order */
	volatile uint32_t mode;		/* 0 1 bit, 1 to grey, 2 grey, 3 to 1 bit, 4 test pattern */
	volatile uint32_t bytes, load_us, load_max;	/* the last load; longest since cleared */
	volatile uint32_t loads, loads_1bit;	/* begun */
	volatile uint32_t shown, turns, late;	/* new grey pictures; times looked for one; pictures not begun because a load was under way */
	volatile uint32_t conv_us, conv_max, conv_sum;	/* making a picture; the sum of all */
	volatile uint32_t to_grey, to_1bit, switch_us, forced;	/* switches; the last one's time; switched without a quiet moment (ACK never high) */
	volatile uint32_t pattern, scan_n, scan_period, scan_down, scan_up, scan_pulse;	/* scan: us from OVSYNC's rise to ACK low, to ACK high, to OVSYNC low */
	volatile uint32_t ack_busy;	/* looks at ACK before a switch that found the panel copying */
};
extern struct grey_stat grey_stat;
/* the probe: written at any time. fast: 1 = 133 ns a byte with the panel's high-speed mode (FLOAD) on, 0 = 267 ns, FLOAD off; from the next switch on */
struct grey_set { volatile uint32_t off, fast, wash; };	/* off: never grey; wash: 0-3 a screen of that level before 1-bit pictures come back, 4 no */
extern struct grey_set grey_set;
extern volatile uint32_t grey_cmd[3];	/* [0] = 1 when [1] pattern, [2] its parameter are written; 0 again when taken */
#endif
