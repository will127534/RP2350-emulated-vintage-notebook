/* adlib.h : the AdLib card at 388h/389h, on a Sound Blaster also at 228h/229h. Built in with -DPC_ADLIB=1 (needs PC_SOUND). The machine's core
 * keeps the two timers and the status, and puts every other register write with its time into a queue; the player's core has the chip itself
 * (opl2.c) and makes the samples when it wants them. Nobody waits for anybody. */
#ifndef PC_ADLIB_H
#define PC_ADLIB_H
#include <stdint.h>

/* the machine */
void adlib_reset(void);
uint8_t adlib_read(int port);
void adlib_write(int port, uint8_t v);

/* the player, always from the same core */
void adlib_init(uint32_t millihz);		/* its true sample rate; before anything else */
uint32_t adlib_now(void);			/* the machine's time in us, 32 bits of it */
int adlib_mix(int32_t *out, int n, uint32_t t);	/* adds n samples; t = the machine's time of the first of them, not after now; 0: nothing to be heard */

#define ADLIB_QUEUE 512				/* writes; if they are more between two calls, the chip is brought to the last state of the registers */
struct adlib_stat {
	uint32_t writes, over;			/* register writes; how often the queue was full */
	uint32_t status, detect;		/* the status was read; it said "timer 1 through" */
	uint32_t keys;				/* notes and drums begun */
	uint32_t samples;			/* made while something sounded */
	uint32_t voices, most;			/* channels sounding now; at most */
	int32_t peak;
	uint32_t depth;				/* most writes that waited */
	uint32_t us;				/* the board: longest time for a buffer */
};
extern struct adlib_stat adlib_stat;

/* the queue; the bench reads it to write down what a program plays */
extern struct adlib_q { volatile uint32_t w, r; uint32_t e[ADLIB_QUEUE]; } adlib_q;	/* time / 32 us << 16 | register << 8 | value */
#endif
