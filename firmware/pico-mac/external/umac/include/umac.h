/*
 * Copyright 2024 Matt Evans
 *
 * Permission is hereby granted, free of charge, to any person
 * obtaining a copy of this software and associated documentation files
 * (the "Software"), to deal in the Software without restriction,
 * including without limitation the rights to use, copy, modify, merge,
 * publish, distribute, sublicense, and/or sell copies of the Software,
 * and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
 * BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
 * ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#ifndef UMAC_H
#define UMAC_H

#include "disc.h"
#include "via.h"
#include "machw.h"

/* Host side of the modem port (SCC channel A).  Set before umac_init(); the
 * callbacks run in umac_loop() context.  All optional. */
struct umac_serial {
        int (*tx_space)(void);          /* nonzero if tx() can take a byte from the Mac */
        void (*tx)(uint8_t data);
        int (*rx_avail)(void);          /* nonzero if rx() has a byte for the Mac */
        uint8_t (*rx)(void);
};
void    umac_set_serial(const struct umac_serial *s);

int     umac_init(void *_ram_base, void *_rom_base, disc_descr_t discs[DISC_NUM_DRIVES]);
int     umac_loop(void);
uint64_t umac_get_global_time_us(void);
void    umac_reset(void);
/* Nonzero once the ROM has finished its memory test and filled in its variables */
int     umac_ram_test_done(void);
/* Trap $AFF1 from guest code: the platform's services (D0.w selector). Weak default answers -1. */
void    umac_service_call(void);
void    umac_opt_disassemble(int enable);
void    umac_mouse(int deltax, int deltay, int button);
void    umac_kbd_event(uint8_t scancode, int down);
void    umac_get_sound_state(int *enabled, int *page2, uint8_t *volume);
uint32_t umac_disc_consume_eject_mask(void);

static inline void      umac_vsync_event(void)
{
        via_caX_event(2);
}

static inline void      umac_1hz_event(void)
{
        via_caX_event(1);
}

/* The Mac's clock chip, in seconds since 1904-01-01 (local time). See src/main.c. */
extern volatile uint32_t umac_rtc_guest_writes;
void     umac_rtc_set_seconds(uint32_t mac_seconds);
uint32_t umac_rtc_get_seconds(void);
void     umac_rtc_tick(void);

/* Guest speed: 68000 cycles per microsecond, times 16 (8 * 16 = the Mac Plus's 8 MHz) */
extern int umac_speed_x16;

/* Return the offset into RAM of the current display buffer */
static inline unsigned int      umac_get_fb_offset(void)
{
#ifdef UMAC_PB100
        return RAM_SIZE;        /* the PowerBook's screen memory follows the Mac's RAM in the host's block (pb100.c) */
#endif
        /* FIXME: Implement VIA RA6/vid.pg2 */
        return RAM_SIZE - ((DISP_WIDTH * DISP_HEIGHT / 8) + 0x380);
}

static inline unsigned int      umac_get_sound_buffer_offset(int page2)
{
        return RAM_SIZE - (page2 ? 0x5f00u : 0x300u);
}

#endif
