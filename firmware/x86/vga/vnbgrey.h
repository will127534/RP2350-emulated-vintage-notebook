/* vnbgrey.h: colour pictures as real grey levels, for a panel that shows four (Sharp LS060S2UD01, 2 bits a dot). README, "Grey".
 * Built in with -DVNB_GREY (vnbgrey.inc, part of vnbrender.c). One renderer, one panel: the state is global. */
#ifndef VNBGREY_H
#define VNBGREY_H
#include "vnbvga.h"
#define VNBGREY_LINE 150	/* bytes in a gate line: 600 dots of 2 bits, the first in the top bits; 800 lines */

enum { GREY_256 = 1, GREY_CGA = 2, GREY_16LO = 4, GREY_16HI = 8 };	/* 256 colours; CGA's four; 16 colours, 320 and 640 or more dots wide */
typedef struct {
	/* may be changed at any time (the probe); then set touched. Four bytes to a word, as the probe writes words */
	volatile uint8_t modes;		/* GREY_*: which pictures are shown in grey */
	volatile uint8_t dither;	/* 4: 4 x 4 ordered dither between two levels, 2: 2 x 2 */
	volatile uint8_t bend;		/* tone curve, sixteenths: light = (1 - bend) x + bend x^2; 12 is close to a power of 1.6 */
	volatile uint8_t gain_set;	/* sixteenths: 16 as the program sends it, more = lighter; 0: found from the picture */
	volatile uint8_t level[4];	/* how light the panel's four levels are: 0 = black .. 255 = white */
	volatile uint32_t touched;
	/* counters */
	volatile uint32_t pictures, bands;	/* pictures converted, strips of 4 lines of them (150 a picture) */
	volatile uint32_t gain, bright;		/* in use, sixteenths; the picture's bright end (2 % of the dots are lighter), 0..255 */
	volatile uint32_t w, h, mode;		/* the picture's own size in pixels; 0 blank, 2 planar, 3 CGA, 4 = 256 colours */
	volatile uint32_t palettes;		/* times the table colour -> grey was made */
} vnbgrey_t;
extern vnbgrey_t vnbgrey;
#define VNBGREY_WORK 3056
extern uint32_t vnbgrey_work[VNBGREY_WORK / 4];	/* the renderer's own memory: the host's to place, zeros at the start */

/* Is what the guest shows now to be shown in grey? 1 yes; 0 no: text, black and white; -1 no telling: the screen is off, or all colours are black for now */
int vnbgrey_wants(const vnbvga_t *v);
/* The picture, filling 800 x 600 whatever its size, as the panel wants it: gate lines (columns, from the left) 0-399 in a, 400-799 in b, the
 * first dot of each at the bottom; flip: panel mounted the other way round. Both must still hold the last picture; all = 1: they do not.
 * Returns 1 if anything was written. Takes the change flags: not to be mixed with vnbvga_render_1bpp unless v->force is set after. */
int vnbgrey_render(vnbvga_t *v, uint8_t *a, uint8_t *b, int flip, int all);
#endif
