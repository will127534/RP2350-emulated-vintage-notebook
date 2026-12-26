/* opl2.h : an OPL2 (YM3812, the AdLib card's chip): nine channels of two operators, rhythm mode, four wave forms. Integer only, no
 * timers and no ports (adlib.c has them). One chip; call everything from one core. */
#ifndef PC_OPL2_H
#define PC_OPL2_H
#include <stdint.h>
#define OPL_CLOCK 49716u		/* samples a second of the chip: 3579545 Hz / 72. Envelopes, vibrato and tremolo are counted in these */
#define OPL_CHUNK 64			/* most samples of one opl_render call */
void opl_init(uint32_t millihz);	/* the rate opl_render makes samples at; every register 0 */
void opl_write(uint8_t reg, uint8_t val);	/* 20h-F5h, 01h, 08h, BDh; the timers' registers do nothing here */
int opl_render(int32_t *mix, int n);	/* adds n samples, one channel at its loudest = +/- 4084 (rhythm twice that); 0 = all silent, nothing touched */
int opl_voices(void);			/* channels with an envelope still running */
extern uint8_t opl_reg[256];		/* what was written */
#endif
