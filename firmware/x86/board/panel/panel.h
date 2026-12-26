/* panel.h: the PC's picture on the notebook's own Sharp LS060S2UD01. The driver is the Mac firmware's (video_ls060.c, unchanged); panel.c is what it wants around it. */
#ifndef PANEL_H
#define PANEL_H
#include <stdint.h>
/* The sense of DOS text. 1: black letters on white, 0: white letters on black as on a PC's tube. The panel has no light of its own (reflective,
 * 16 % reflectivity): a white screen is the readable one, as on the Mac and in Windows. Graphics (Windows) are not touched by it: white stays white. */
#define PANEL_DOS_BLACK_ON_WHITE 1

/* On core 0, in the Mac firmware's order: panel_pins() after the clock is set, then the PSRAM, then panel_start(). frame: 800 x 600, 100 bytes a line,
 * bit 7 left, 1 = BLACK (the Mac's sense, which the driver turns round) */
void panel_pins(void);
void panel_start(uint8_t *frame);
/* lines y0..y1 of the frame were written: after the writing, from any core */
void panel_changed(int y0, int y1);
/* All the time from core 0's loop, at least every 4 ms at best. Returns 1 when a picture has just gone out: the best moment to draw the next one,
 * 13 ms and more before the driver takes it. Holds also the watch on the power switch (panel to standby before the supply goes). */
int panel_poll(void);
extern volatile uint32_t panel_hold;	/* the probe sets 1: no more pictures are sent, the panel keeps the last (to measure what sending costs) */
#endif
