/* The reference's VGA (tiny386/vga.c, compiled unchanged inside refglue.c) with its insides reachable, for the recorder
 * and the comparisons. Test code only: nothing of it is in vnbvga. */
#include <stdint.h>
#include <stdio.h>
#include "vga.h"
typedef struct {
	uint8_t sr_index, gr_index, cr_index, ar_index, ar_flip, msr, fcr, dac_mask, dac_state, dac_sub, dac_rd, dac_wr, dac_tmp[3];
	uint8_t sr[8], gr[16], cr[25], ar[21], dac[768];
	uint16_t vbe_index, vbe[11];
	uint32_t vbe_start, latch;
} snap_t;
void ref_get(VGAState *s, snap_t *t);
void ref_set(VGAState *s, const snap_t *t);
uint8_t *ref_vram(VGAState *s);
/* the whole picture now, with the cursor and the blinking characters in the given phase */
void ref_frame(VGAState *s, int cursor, int blink);
void ref_phase(VGAState *s, int *cursor, int *blink);
uint64_t hash64(const void *p, size_t n);

/* the log: one byte of kind, then */
enum { L_OUT = 1,	/* port - 3B0h, value */
	L_IN,		/* the same */
	L_W8, L_W16, L_W32,	/* offset from A0000h (3 bytes), value */
	L_WS,		/* offset (3), length (2), the bytes: a run */
	L_R8,		/* offset (3), what was read */
	L_VOUT, L_VIN,	/* 1CEh / 1CFh: 0 or 1, value (2) */
	L_FRAME,	/* cursor phase, blink phase, hash of the reference's 800 x 600 picture (8), name (16) */
	L_SNAP,
	L_TICK };	/* the reference's vertical retrace: 60 a second of the recorder's time */	/* snap_t, 256 KB of video memory: always first */
extern FILE *vlog;
extern long (*cyc_hook)(void);		/* recorder: the instruction count, and when the guest last wrote to the screen */
extern long last_cyc; extern uint32_t last_us;
void log_start(VGAState *s, const char *name);
void log_frame(VGAState *s, const uint8_t *fb, const char *name);
