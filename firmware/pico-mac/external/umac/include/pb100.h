/* PowerBook 100 machine (src/pb100.c), built instead of the Mac Plus (src/main.c) with -DUMAC_PB100 */
#ifndef PB100_H
#define PB100_H
#include <stdint.h>
#include <stdio.h>
#include "disc.h"

#ifndef UMAC_MEMSIZE
#define UMAC_MEMSIZE    8192
#endif
#define PB_RAM_SIZE     (1024u * UMAC_MEMSIZE)
#define PB_ROM_ADDR     0x900000u
#define PB_ROM_SIZE     0x40000u
/* The picture: 640 x 400 as the real machine has it, or 800 x 600 (-DPB_WIDTH=800 -DPB_HEIGHT=600), for which the ROM is changed
 * at load (pb_screen_patch in pb100.c) and the screen memory takes the whole 64 KB the machine decodes for it. */
#ifndef PB_WIDTH
#define PB_WIDTH        640
#define PB_HEIGHT       400
#endif
#if PB_WIDTH == 640 && PB_HEIGHT == 400
#define PB_VRAM_ADDR    0xfa8000u
#define PB_VRAM_SIZE    0x8000u
#elif PB_WIDTH == 800 && PB_HEIGHT == 600
#define PB_VRAM_ADDR    0xfa0000u
#define PB_VRAM_SIZE    0x10000u
#else
#error "PB_WIDTH x PB_HEIGHT: 640x400 or 800x600"
#endif

struct pb100_battery { uint8_t volts_byte; uint8_t charger; };
extern struct pb100_battery pb100_battery;
extern int pb_trace, pb_watch_vector, guest_trap_patch_active;

void     pb100_set_rom_low(uint8_t *copy_128k);       /* optional, before pb100_init(): the ROM's first 128 KB in faster memory */
void     pb100_rom_patch(uint8_t *rom);               /* once, on the ROM image, before pb100_init() */
int      pb100_init(void *ram_base, void *rom_base, disc_descr_t discs[DISC_NUM_DRIVES]);
int      pb100_loop(void);
void     pb100_set_seconds(uint32_t mac_seconds);     /* the clock the power manager keeps */
void     pb100_vsync_event(void);
void     pb100_1hz_event(void);
uint64_t pb100_time_us(void);
uint8_t *pb100_vram(void);
void     pb100_mouse(int dx, int dy, int button);     /* trackball movement since the last call, button held */
void     pb100_key(uint8_t code, int down);           /* Mac key code (ADB), 0x00 = A ... */
int      pb100_sound_frame(int16_t *out, unsigned n); /* one screen tick of sound, 370 samples at 22.257 kHz; 0 = silent */
void     pb100_lid(int closed);                       /* the notebook's lid switch: shut = the Mac stands still, see pb100.c */
int      pb100_power_state(void);                     /* 0 running, 1 asleep, 2 shut down: a key press starts it again */
void     pb100_dump_trace(FILE *f);
#endif
