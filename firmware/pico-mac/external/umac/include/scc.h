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

#ifndef SCC_H
#define SCC_H

/* Callbacks for various SCC events: */
struct scc_cb {
        void (*irq_set)(int status);
        /* Channel A (modem port) byte stream.  All optional. */
        int (*tx_space)(void);          /* nonzero if tx() can take a byte */
        void (*tx)(uint8_t data);
        int (*rx_avail)(void);          /* nonzero if rx() has a byte */
        uint8_t (*rx)(void);
};

void    scc_init(struct scc_cb *cb);
/* The 68000 RESET line: interrupts off and cleared */
void    scc_reset(void);
void    scc_write(unsigned int address, uint8_t data);
uint8_t scc_read(unsigned int address);
/* Call regularly: raises interrupts for bytes the host side queued */
void    scc_poll(void);
/* Set a new state for the DCD pins: */
void    scc_set_dcd(int a, int b);

#endif

