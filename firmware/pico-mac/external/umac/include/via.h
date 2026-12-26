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

#ifndef VIA_H
#define VIA_H

#include <stdio.h>

/* Callbacks for various VIA events: */
struct via_cb {
        void (*ra_change)(uint8_t val);
        void (*rb_change)(uint8_t val);
        uint8_t (*ra_in)(void);
        uint8_t (*rb_in)(void);
        void (*sr_tx)(uint8_t val);
        void (*irq_set)(int status);
};

void    via_init(struct via_cb *cb);
/* The 68000 RESET line: interrupts off and cleared, timers stopped */
void    via_reset(void);
void    via_write(unsigned int address, uint8_t data);
uint8_t via_read(unsigned int address);
void    via_tick(uint64_t time);
/* Trigger an event on CA1 or CA2: */
void    via_caX_event(int ca);
void    via_irq_raise(uint8_t ifr_bits);
uint8_t via_get_ora(void);
void    via_sr_rx(uint8_t val);
uint32_t via_next_event_us(uint32_t max_us);
uint32_t via_debug_timer_write_count(void);
uint32_t via_debug_timer_read_count(void);
uint32_t via_debug_t1_service_count(void);
void    via_get_sound_output_state(int *pb7_timer_output_enabled,
                                   int *pb7_square_wave,
                                   int *pb7_level,
                                   int *t1_running,
                                   uint16_t *t1_latch);
void    via_get_debug_state(uint8_t *acr,
                            uint8_t *ddrb,
                            uint8_t *rb,
                            uint8_t *ier,
                            uint8_t *ifr);
void    via_get_pb7_activity(uint32_t *edge_count, int *level);

#endif
