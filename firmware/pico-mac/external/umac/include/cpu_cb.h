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

#ifndef CPU_CB_H
#define CPU_CB_H

#include <inttypes.h>
#include "machw.h"

/* Note unsigned int instead of uint32_t, to make types exactly match
 * Musashi ;(
 */
unsigned int    cpu_read_byte(unsigned int address);
unsigned int    cpu_read_word(unsigned int address);
unsigned int    cpu_read_long(unsigned int address);
void            cpu_write_byte(unsigned int address, unsigned int value);
void            cpu_write_word(unsigned int address, unsigned int value);
void            cpu_write_long(unsigned int address, unsigned int value);
void            cpu_pulse_reset(void);
void            cpu_set_fc(unsigned int fc);
int             cpu_irq_ack(int level);
void            cpu_instr_callback(int pc);

extern unsigned int (*cpu_read_instr)(unsigned int address);
extern int guest_trap_patch_active;
extern int overlay;
extern unsigned char *_ram_base, *_rom_base;
#ifdef UMAC_PB100
extern unsigned char *pb_rom_low;       /* the ROM's first 128 KB, maybe a copy in faster memory (pb100.c) */
#endif

/* This is special: an aligned 16b opcode, and will never act on MMIO.
 */
static inline unsigned int    cpu_read_instr_word(unsigned int address)
{
#ifdef UMAC_PB100
        if (__builtin_expect(!overlay, 1)) {            /* PowerBook 100: RAM from 0, the 256 KB ROM at 0x900000 */
                unsigned int a = address & 0xfffffe;

                if (a < RAM_SIZE)
                        return __builtin_bswap16(*(unsigned short *)(_ram_base + a));
                if ((a & 0xf00000) == 0x900000)
                        return __builtin_bswap16(*(unsigned short *)((a & 0x20000 ? _rom_base : pb_rom_low) + (a & 0x3fffe)));
        }
#elif UMAC_MEMSIZE == 4096 || UMAC_MEMSIZE == 8192
        if (__builtin_expect(!overlay, 1)) {            /* RAM from 0, ROM right after it: no call needed */
                unsigned int a = address & 0xfffffe;

                if (a < RAM_SIZE)
                        return __builtin_bswap16(*(unsigned short *)(_ram_base + a));
                if ((a & 0xf00000) == ROM_ADDR)
                        return __builtin_bswap16(*(unsigned short *)(_rom_base + (a & 0x1ffff)));
        }
#endif
        return cpu_read_instr(address);
}

#endif
