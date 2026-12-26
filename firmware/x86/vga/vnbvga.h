/* vnbvga: a small VGA for the vnb386 PC, and its picture as black and white dots for an 800 x 600 panel.
 * C99, no malloc, no libc beyond memcpy / memset / memcmp, little-endian host. See README.md.
 *
 * Video memory: 256 KB given by the host, 4-byte aligned. Byte 4*a + p is plane p at VGA address a, so one 32-bit word
 * is the same byte of all four planes (what a latch holds). Chain-4 (mode 13h) reaches 64 KB of it, kept as bytes in a row
 * while chain-4 is on (vnbvga.c, turn()). */
#ifndef VNBVGA_H
#define VNBVGA_H
#include <stdint.h>
#include "../cpu/memwin.h"

#ifndef VNBVGA_TURN
#define VNBVGA_TURN 1			/* chain-4 as an IBM VGA has it (vnbvga.c, turn()); 0: as tiny386's, for comparisons with it */
#endif
#define VNBVGA_VRAM 0x40000u		/* what the VGA uses; vram_size must be at least this */
#define VNBVGA_BLOCKS 1024		/* change flags: one byte for each 64 VGA addresses (256 bytes of vram) */

typedef struct { uint32_t e0, x0, e1, x1; } vnb_mux_t;	/* a function of the 4-bit colour, 8 dots at a time */

/* Options of the 1-bit picture (v->opt); change them at any time. 0 is the notebook's default: 16-colour pictures 640 dots and
 * more wide become light grey -> white, dark grey -> chessboard, everything else black or white by its brightness. */
#define VNB_BLACK_IS_1	1	/* a black dot is a 1 bit (otherwise white is 1) */
#define VNB_TEXT_1TO1	2	/* text as 9 x 16 cells, centred; otherwise 10 dots wide and stretched 3:2 */
#define VNB_NO_HALO	4	/* leave the dither dots beside letters and lines (for comparison pictures) */
#define VNB_BAYER	8	/* 16 colours through a 4 x 4 Bayer matrix (for comparison pictures) */
#define VNB_TEXT_NEGATIVE 16	/* text modes with black and white exchanged (black letters on a white screen) */
#define VNB_LSB_LEFT	32	/* the leftmost dot is bit 0 of a byte, not bit 7 */
#define VNB_ENLARGE	64	/* two-colour 640 x 480 pictures (mode 11h) enlarged 5:4 to fill 800 x 600 */
#define VNB_ENL_COPY	128	/* ... by doubling every fourth line and column (for comparison pictures) */
#define VNB_DITHER	256	/* 16-colour pictures with a pattern for every brightness (coloured schemes, pictures) */

typedef struct vnbvga {
	/* --- what a guest access to video memory needs --- */
	uint32_t *vram;
	uint32_t win_start, win_size;	/* the guest addresses that answer now (size 0: none) */
	uint32_t p, q;			/* planar writes: new word = (E & p) ^ q, E = the CPU's byte on all planes */
	uint32_t wmask;			/* map mask, a byte for each plane */
	uint32_t latch;
	uint8_t kind;			/* 0 planar, 1 chain-4, 2 odd/even, 3 flat (below) */
	uint8_t stale;			/* p and q have to be worked out again */
	uint8_t rot;			/* rotate count of E */
	uint8_t nibble;			/* write mode 2: E comes from the low 4 bits, bit n to plane n */
	uint8_t rshift;			/* read mode 0: 8 * plane */
	uint8_t rmode1;
	uint8_t oe_plane;		/* odd/even: plane pair, 0 or 2 */
	uint8_t wmode, func;
	uint8_t mirror;			/* the window is 128 KB and its second half shows the first again (fold()) */
	uint32_t bitmask, setval, setmask;	/* GR8, GR0, GR1 spread over the planes */
	uint32_t ccval, ccmask;		/* GR2, GR7 the same way */
	memwin_t win;			/* for the CPU core: writes of single bytes that need none of the functions below */
	volatile uint8_t dirty[VNBVGA_BLOCKS];
	volatile uint8_t font_touched, pal_touched;

	/* --- the flat path: plane 0 is in flat_buf for now, and the CPU reads and writes it there by itself --- */
	uint8_t *flat_buf;		/* 64 KB, 4-byte aligned; NULL: never */
	void (*flat_map)(void *, uint8_t *);
	void *flat_arg;
	volatile uint8_t flat_on;
	uint8_t flat_wait;		/* polls without a register write until the next look whether it may be entered */

	/* --- registers --- */
	uint8_t sr_index, gr_index, cr_index, ar_index, ar_flip;
	uint8_t sr[8], gr[16], cr[0x19], ar[0x15];
	uint8_t msr, fcr, polls;
	uint8_t dac_mask, dac_state, dac_sub, dac_rd, dac_wr, dac_tmp[3];
	uint8_t dac[768];
	uint16_t vbe_index, vbe[11];
	uint32_t vbe_start;

	/* --- the host's clock --- */
	uint32_t (*now_us)(void *);
	void *now_arg;
	int8_t hold_cursor, hold_blink;	/* -1: from the clock; 0 / 1: fixed (tests) */

	/* --- the 1-bit picture --- */
	uint16_t opt, last_opt;
	uint8_t rule;			/* the tables are made by the default rule, not for dithering */
	uint8_t blanks;			/* renders in a row that found the screen off */
	uint8_t force;			/* draw everything the next time */
	int16_t changed_y0, changed_y1;	/* after a render that returned 1: the panel lines written */
	uint32_t seen[VNBVGA_BLOCKS / 32];
	uint32_t sig[14];		/* what the picture was last drawn from */
	uint8_t *last_dst;
	uint8_t tone[16];		/* the 16 colours as 0 (black) .. 8 (white), 9 = one white dot in 32 */
	uint8_t lum16[16];
	uint32_t pal_sum;		/* of the 16 colours the tables were made from */
	vnb_mux_t mdots[8], mlight, mdark, mblack, mwhite;
	uint8_t plain_bw;		/* colour 0 is the only black, colour 15 the only white */
	uint8_t two;			/* two-colour picture: 1-4 the dots are plane 0-3, 5 all planes ORed; +8 inverted; 15 other */
	uint8_t two_planes;		/* the AR12 that was worked out for */
	uint32_t rowblink[2];		/* text rows with blinking characters in them */
	uint32_t last_cursor;		/* position, shape and phase as last drawn */
	int16_t last_cursor_row;
	uint8_t last_blink;
} vnbvga_t;

void vnbvga_init(vnbvga_t *v, uint8_t *vram, uint32_t vram_size);
/* microseconds, free running, may wrap; without one, 3DAh steps through its phases as it is read */
void vnbvga_set_clock(vnbvga_t *v, uint32_t (*now_us)(void *), void *arg);

/* 3B4/3B5, 3BA, 3C0-3CF, 3D4/3D5, 3DA. A 16-bit port access is two of these, low byte first. */
uint8_t vnbvga_in(vnbvga_t *v, uint16_t port);
void vnbvga_out(vnbvga_t *v, uint16_t port, uint8_t val);
/* 1CEh / 1CFh, 16 bits wide: the Bochs display interface, 16-colour modes only */
uint16_t vnbvga_vbe_in(vnbvga_t *v, uint16_t port);
void vnbvga_vbe_out(vnbvga_t *v, uint16_t port, uint16_t val);

/* The flat path, for a one-plane driver at 800 x 600 (../windrv; README "The flat path"). While the registers make a plain access to
 * A0000-AFFFF nothing but a read or write of plane 0, and plane 0 the picture, plane 0 lives in buf (64 KB, 4-byte aligned) and
 * map(arg, buf) has told the CPU to go there itself; map(arg, NULL): no more. The functions below stay right all the time.
 * The panel's frame must be 800 x 600. Call vnbvga_flat_poll() once a run slice: it is where the path is entered. Everything
 * here belongs to the guest's core; only the renderer may be on another. */
void vnbvga_set_flat(vnbvga_t *v, uint8_t *buf, void (*map)(void *arg, uint8_t *host), void *arg);
#define VNBVGA_FLAT_WAIT 16		/* polls (run slices) without a register write before it is entered */
void vnbvga_flat_enter(vnbvga_t *v);	/* if the registers allow it */
static inline void vnbvga_flat_poll(vnbvga_t *v) { if (v->flat_wait && !--v->flat_wait) vnbvga_flat_enter(v); }
/* plane 0 of the video memory made equal to buf, for tests that look into it; the path stays as it is */
void vnbvga_flat_sync(vnbvga_t *v);
int vnbvga_flat_picture(const vnbvga_t *v);	/* vnbrender.c: is the picture plane 0 from address 0 on, 800 x 600, 1 = white? */

/* Guest memory; addr is the physical address, A0000-BFFFF. */
uint8_t vnbvga_mem_read(vnbvga_t *v, uint32_t addr);
uint16_t vnbvga_mem_read16(vnbvga_t *v, uint32_t addr);
uint32_t vnbvga_mem_read32(vnbvga_t *v, uint32_t addr);
void vnbvga_mem_write(vnbvga_t *v, uint32_t addr, uint8_t val);
void vnbvga_mem_write16(vnbvga_t *v, uint32_t addr, uint16_t val);
void vnbvga_mem_write32(vnbvga_t *v, uint32_t addr, uint32_t val);
/* String instructions, the same result as one access after another, addresses going up:
 * REP STOS: count elements of unit (1, 2, 4) bytes; REP MOVS from RAM: n bytes; REP MOVS to RAM: n bytes;
 * REP MOVS inside video memory: count elements of unit bytes, down = 1 with the direction flag set (addresses as in
 * SI and DI, of the first element moved). */
void vnbvga_mem_fill(vnbvga_t *v, uint32_t addr, uint32_t val, unsigned unit, uint32_t count);
void vnbvga_mem_write_run(vnbvga_t *v, uint32_t addr, const uint8_t *src, uint32_t n);
void vnbvga_mem_read_run(vnbvga_t *v, uint32_t addr, uint8_t *dst, uint32_t n);
void vnbvga_mem_copy(vnbvga_t *v, uint32_t dst, uint32_t src, unsigned unit, uint32_t count, int down);

/* The panel's frame, dst_stride bytes a line. Keeps to what changed since the last call with the same dst (which must
 * still hold that picture), returns 1 if it wrote anything. May run on another core than the guest's accesses. */
int vnbvga_render_1bpp(vnbvga_t *v, uint8_t *dst, int dst_w, int dst_h, int dst_stride);
/* The whole picture in 0x00RRGGBB, centred, for tests. dst_stride in bytes. Returns 0 if it does not fit. */
int vnbvga_render_rgb(vnbvga_t *v, uint32_t *dst, int dst_w, int dst_h, int dst_stride);
#endif
