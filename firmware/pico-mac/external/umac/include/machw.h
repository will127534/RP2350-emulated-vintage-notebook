/*
 * Copyright 2024 Matt Evans
 *
 * Portions of the {READ,WRITE}_{BYTE,WORD,LONG} macros are from
 * Musashi, Copyright 1998-2002 Karl Stenerud.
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

#ifndef MACHW_H
#define MACHW_H

#include "rom.h"

/* A Mac Plus stops at 4 MB of RAM because its ROM starts there. UMAC_MEMSIZE above 4096 (8192 is the most: the serial chip
 * and the rest follow at 0x900000) lets the RAM run on to 8 MB with the ROM, patched in rom.c to run there, at 0x800000.
 * The SCSI chip's address (0x580000, inside the RAM now) moves to SCSI_ADDR, where nothing answers, as before.
 * System 7's own patches for this ROM jump to fixed ROM addresses: the disk needs tools/relocate_rom_refs.py, and the one
 * that tool cannot reach (SysBeep's call of the ROM beep) is put right in memory by guest_fix_beep_rom_address() in main.c. */
#ifdef UMAC_PB100
/* PowerBook 100 (src/pb100.c): RAM to 8 MB and the ROM at 0x900000 as built */
#define ROM_ADDR        0x900000
#define RAM_LOW_MASK    0x800000
#define SCSI_ADDR       0xf90000
#elif UMAC_MEMSIZE > 4096
#define ROM_ADDR        0x800000
#define RAM_LOW_MASK    0x800000        /* with the overlay off, RAM is every address without these bits */
#define SCSI_ADDR       0xc80000
#else
#define ROM_ADDR        0x400000        /* Regular base (and 0, when overlay=0 */
#define RAM_LOW_MASK    0xc00000
#endif
#define RAM_SIZE        (1024*UMAC_MEMSIZE)
#define RAM_HIGH_ADDR   0x600000

#define PV_SONY_ADDR    0xc00069        /* Magic address for replacement driver PV ops */

////////////////////////////////////////////////////////////////////////////////
// RAM accessors
//
// This isn't a wonderful place, but RAM access is needed in various files.

extern uint8_t *_ram_base;
extern uint8_t *_rom_base;

static inline uint8_t *ram_get_base(void)
{
        return _ram_base;
}

static inline uint8_t *rom_get_base(void)
{
        return _rom_base;
}

extern int overlay;

/* Short paths for the Mac's ordinary memory accesses (UMAC_FAST, see fast limits in main.c). A Mac address below a limit
 * goes straight to RAM: rd for reads and for the operand words that follow an opcode, wr for writes (it stops below the
 * screen, whose writes are noted for the display), op for the opcode fetch in the CPU loop. All are 0 while the ROM
 * overlay is on, and op is 0 while a patched trap waits to be put back; everything else takes the full decode in main.c
 * as before. The CPU core keeps its own copy (m68k_set_fast_limits). */
#ifndef UMAC_FAST
#define UMAC_FAST       0
#endif
#if UMAC_FAST
struct umac_fast { unsigned int rd, wr, op; };
extern struct umac_fast umac_fast;
void m68k_set_fast_limits(unsigned int rd, unsigned int wr, unsigned int op);
#ifdef UMAC_RAM_FIXED_BASE
#define UMAC_RAM        ((uint8_t *)(UMAC_RAM_FIXED_BASE))     /* on the board the RAM's address is a constant */
#else
#define UMAC_RAM        _ram_base
#endif
#endif

#define ADR24(x)                        ((x) & 0xffffff)

/* Let's do it like this:
 *
 * When overlay=1:  (reset)
 *  - ROM is at 0-0x10_0000 (hm, to 0x40_0000 pretty much) and 0x40_0000-0x50_0000
 *  - RAM is at 0x60_0000-0x80_0000
 *
 * When overlay=0:
 *  - ROM is at 0x40_0000-0x50_0000
 *  - RAM is at 0-0x40_0000
 *  - manuals say 0x60_0000-0x80_00000 is "unassigned", but may as well make RAM here too
 *
 * i.e. RAM is 60-80, or !overlay and 0.  And ROM is 40-50, or overlay and 0.
 */
#define IS_ROM(x)       (((ADR24(x) & 0xf00000) == ROM_ADDR) || (overlay && (ADR24(x) & 0xf00000) == 0))
/* RAM: always at 0x600000-0x7fffff, sometimes at 0 (0 most likely so check first!) */
#define IS_RAM(x)       ((!overlay && ((ADR24(x) & RAM_LOW_MASK) == 0)) || ((ADR24(x) & 0xe00000) == RAM_HIGH_ADDR))

/* For regular power-of-two memory sizes, this should resolve to a
 * simple mask (i.e. be fast).  For non-Po2 (e.g. a Mac208K), this
 * involves a divide when an access is made off the end of memory.
 * But, that should never happen post-boot.
 */
static inline unsigned int clamp_ram_addr(unsigned int x)
{
        x = ADR24(x);
        return x >= RAM_SIZE ? (x % RAM_SIZE) : x;
}

#define CLAMP_RAM_ADDR(x)             clamp_ram_addr((unsigned int)(x))

#define IS_VIA(x)       ((ADR24(x) & 0xe80000) == 0xe80000)
#define IS_IWM(x)       ((ADR24(x) >= 0xdfe1ff) && (ADR24(x) < (0xdfe1ff + 0x2000)))
#define IS_SCC_RD(x)    ((ADR24(x) & 0xf00000) == 0x900000)
#define IS_SCC_WR(x)    ((ADR24(x) & 0xf00000) == 0xb00000)
#if UMAC_MEMSIZE > 4096
#define IS_DUMMY(x)     (((ADR24(x) >= 0x800000) && (ADR24(x) < 0x9ffff8)) || ((ADR24(x) & 0xf80000) == SCSI_ADDR))
#else
#define IS_DUMMY(x)     (((ADR24(x) >= 0x800000) && (ADR24(x) < 0x9ffff8)) || ((ADR24(x) & 0xf00000) == 0x500000))
#endif
#define IS_TESTSW(x)    (ADR24(x) >= 0xf00000)


/* Unaligned/BE read/write macros from Mushashi: */
#define READ_BYTE(BASE, ADDR)           (BASE)[ADDR]
#define READ_WORD(BASE, ADDR)           (((BASE)[ADDR]<<8) |            \
                                         (BASE)[(ADDR)+1])
#define READ_LONG(BASE, ADDR)           (((BASE)[ADDR]<<24) |           \
                                         ((BASE)[(ADDR)+1]<<16) |       \
                                         ((BASE)[(ADDR)+2]<<8) |        \
                                         (BASE)[(ADDR)+3])
#define READ_WORD_AL(BASE, ADDR)         (__builtin_bswap16(*(uint16_t *)&(BASE)[(ADDR)]))

#define WRITE_BYTE(BASE, ADDR, VAL)     do { \
                (BASE)[ADDR] = (VAL)&0xff;   \
        } while(0)
#define WRITE_WORD(BASE, ADDR, VAL)     do {                            \
                (BASE)[ADDR] = ((VAL)>>8) & 0xff;                       \
                (BASE)[(ADDR)+1] = (VAL)&0xff;                          \
        } while(0)
#define WRITE_LONG(BASE, ADDR, VAL)     do {                            \
                (BASE)[ADDR] = ((VAL)>>24) & 0xff;                      \
                (BASE)[(ADDR)+1] = ((VAL)>>16)&0xff;                    \
                (BASE)[(ADDR)+2] = ((VAL)>>8)&0xff;                     \
                (BASE)[(ADDR)+3] = (VAL)&0xff;                          \
        } while(0)

/* One bus access instead of four (little-endian host that can read unaligned: Cortex-M33, PC, Pi) */
static inline uint32_t mem_rd16(const uint8_t *p) { uint16_t v; __builtin_memcpy(&v, p, 2); return __builtin_bswap16(v); }
static inline uint32_t mem_rd32(const uint8_t *p) { uint32_t v; __builtin_memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void mem_wr16(uint8_t *p, uint32_t v) { uint16_t w = __builtin_bswap16((uint16_t)v); __builtin_memcpy(p, &w, 2); }
static inline void mem_wr32(uint8_t *p, uint32_t v) { v = __builtin_bswap32(v); __builtin_memcpy(p, &v, 4); }

/* Which 512-byte pieces of the screen the Mac has written, for the display to copy (piece n starts 4 bytes early) */
extern volatile uint8_t umac_fb_dirty[128];
#define FB_BYTES                        (DISP_WIDTH * DISP_HEIGHT / 8)
#define FB_MARK(a)                      do { uint32_t o_ = (uint32_t)(a) - (RAM_SIZE - (FB_BYTES + 0x380) - 4); \
                                             if (o_ < FB_BYTES + 4) umac_fb_dirty[o_ >> 9] = 1; } while (0)

/* Specific RAM/ROM access: */

#define RAM_RD8(addr)                   READ_BYTE(_ram_base, addr)
#define RAM_RD16(addr)                  mem_rd16(_ram_base + (addr))
#define RAM_RD_ALIGNED_BE16(addr)       READ_WORD_AL(_ram_base, addr)
#define RAM_RD32(addr)                  mem_rd32(_ram_base + (addr))

#define RAM_WR8(addr, val)              WRITE_BYTE(_ram_base, addr, val)
#define RAM_WR16(addr, val)             mem_wr16(_ram_base + (addr), val)
#define RAM_WR32(addr, val)             mem_wr32(_ram_base + (addr), val)

#define ROM_RD8(addr)                   READ_BYTE(_rom_base, addr)
#define ROM_RD16(addr)                  mem_rd16(_rom_base + (addr))
#define ROM_RD_ALIGNED_BE16(addr)       READ_WORD_AL(_rom_base, addr)
#define ROM_RD32(addr)                  mem_rd32(_rom_base + (addr))

#endif
