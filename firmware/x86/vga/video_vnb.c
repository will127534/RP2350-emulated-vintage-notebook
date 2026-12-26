/* video_vnb.c : see video_vnb.h. With -DAS_VIDEO_REF it also stands in for x86/pc/video_ref.c, for that folder's pcbench
 * (test/buildpc.sh): in colour into pcbench's frame buffer; with VNB_PGM=<file> in the environment each full redraw also
 * writes the panel's picture there, with VNB_OPT=<n> as its options. VNB_FLAT=0: without the flat path. VNB_DRAW=0: no pictures but for
 * `shot' (to count what the rest costs). VNB_HASH=<file>: a line for every
 * picture (60 a second of the machine's time), to compare two runs. With -DVNB_FLAT_STAT each full redraw says on stderr what the CPU called. */
#include <stddef.h>
#include "video_vnb.h"

static struct {
	uint8_t *frame; int w, h, stride; uint32_t now;
	uint8_t *flat; void (*map)(void *, uint32_t, uint32_t, uint8_t *); void *cpu;
} O;
#ifdef VNB_FLAT_STAT		/* bench: what still comes through the functions below */
#include <stdio.h>
#include <stdlib.h>
static unsigned long n_rd, n_wr, n_ws, n_enter, n_leave;
static int last_p, last_v, flat_test;	/* flat_test (VNB_FLAT): 2 the CPU is not told; + 4 the latch is 0 after leaving */
#define N(x) x++
#define LAST(p, v) (last_p = p, last_v = v)
#else
#define N(x)
#define LAST(p, v)
#endif

static uint32_t polled(void *c) { (void)c; return O.now; }
static uint8_t pr(void *c, int p) { return vnbvga_in(c, p); }
static void pw(void *c, int p, uint8_t v) { LAST(p, v); vnbvga_out(c, p, v); }
static void pw2(void *c, int p, uint16_t v) { LAST(p, v); vnbvga_out(c, p, v); vnbvga_out(c, p + 1, v >> 8); }
static uint16_t vr(void *c, int p) { return vnbvga_vbe_in(c, p); }
static void vw(void *c, int p, uint16_t v) { LAST(p, v); vnbvga_vbe_out(c, p, v); }
/* addresses outside A0000-BFFFF are outside vnbvga's window as well: ones, and nothing */
static uint8_t r8(void *c, uint32_t a) { N(n_rd); return vnbvga_mem_read(c, a); }
static uint16_t r16(void *c, uint32_t a) { N(n_rd); return vnbvga_mem_read16(c, a); }
static uint32_t r32(void *c, uint32_t a) { N(n_rd); return vnbvga_mem_read32(c, a); }
static void w8(void *c, uint32_t a, uint8_t v) { N(n_wr); vnbvga_mem_write(c, a, v); }
static void w16(void *c, uint32_t a, uint16_t v) { N(n_wr); vnbvga_mem_write16(c, a, v); }
static void w32(void *c, uint32_t a, uint32_t v) { N(n_wr); vnbvga_mem_write32(c, a, v); }
static bool ws(void *c, uint32_t a, uint8_t *b, int n) { N(n_ws); vnbvga_mem_write_run(c, a, b, n); return true; }
static void poll(void *c, uint32_t us) { O.now = us; vnbvga_flat_poll(c); }
static void to_cpu(void *c, uint8_t *host)
{
	(void)c;
#ifdef VNB_FLAT_STAT
	vnbvga_t *v = c;
	if (host) { n_enter++; fprintf(stderr, "%.3f s: flat path entered\n", O.now / 1e6); }
	else { n_leave++; fprintf(stderr, "%.3f s: left at port %x value %x (sr %x gr %x cr %x ar %x)\n", O.now / 1e6, last_p, last_v, v->sr_index, v->gr_index, v->cr_index, v->ar_index); }
	if (!host && flat_test & 4) { v->latch = 0; v->stale = 1; }
	if (flat_test & 2) return;
#endif
	O.map(O.cpu, 0xa0000, host ? 0x10000 : 0, host);
}
static void set_direct(void *c, void (*map)(void *, uint32_t, uint32_t, uint8_t *), void *cpu)
{
	O.map = map; O.cpu = cpu;
	if (O.flat) vnbvga_set_flat(c, O.flat, to_cpu, c);
}
void video_vnb_flat(uint8_t *buf) { O.flat = buf; }
static int draw(void *c, int full)
{
	vnbvga_t *v = c;
	if (full) v->force = 1;
	return vnbvga_render_1bpp(v, O.frame, O.w, O.h, O.stride);
}

void video_vnb_init(video_if *vi, vnbvga_t *v, uint8_t *vram, uint32_t vram_size, uint8_t *frame, int w, int h, int stride, uint32_t (*now_us)(void *))
{
	vnbvga_init(v, vram, vram_size);
	vnbvga_set_clock(v, now_us ? now_us : polled, NULL);
	O.flat = NULL;
	O.frame = frame; O.w = w; O.h = h; O.stride = stride;
	*vi = (video_if){ .ctx = v, .port_read = pr, .port_write = pw, .port_write16 = pw2, .vbe_read16 = vr, .vbe_write16 = vw,
		.mem_read8 = r8, .mem_read16 = r16, .mem_read32 = r32, .mem_write8 = w8, .mem_write16 = w16, .mem_write32 = w32,
		.mem_write_string = ws, .poll = poll, .draw = draw, .set_direct = set_direct };
#ifndef VNB_NO_WIN		/* bytes the CPU core writes by itself (vnbvga.c, window()) */
	vi->win = &v->win;
#endif
}

#ifdef AS_VIDEO_REF
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "video_ref.h"
uint32_t get_uticks(void);
static uint32_t ticks(void *c) { (void)c; return get_uticks(); }
static uint8_t panel[60000], *colour;
static int cw, ch;
static uint32_t drawn;
static int draw_both(void *c, int full)
{
	const char *f = getenv("VNB_PGM");
	static int never = -1;
	if (never < 0) never = getenv("VNB_DRAW") && !atoi(getenv("VNB_DRAW"));
	if (!full && (never || get_uticks() - drawn < 16667)) return 0;
	drawn = get_uticks();
	int r = draw(c, 0);
	static FILE *hf;
	if (!hf && getenv("VNB_HASH")) hf = fopen(getenv("VNB_HASH"), "w");
	if (hf) {
		uint64_t h = 0xcbf29ce484222325u;
		for (int i = 0; i < 60000; i += 4) { uint32_t w; memcpy(&w, panel + i, 4); h = (h ^ w) * 0x100000001b3u; }
		fprintf(hf, "%u %016llx%s\n", drawn, (unsigned long long)h, full ? " shot" : "");
		if (full) fflush(hf);
	}
#ifdef VNB_FLAT_STAT
	if (full) fprintf(stderr, "calls: read %lu write %lu string %lu; flat path entered %lu left %lu, now %d\n", n_rd, n_wr, n_ws, n_enter, n_leave, ((vnbvga_t *)c)->flat_on);
#endif
	if (!full) return r;
	if (getenv("VNB_STATE")) {	/* registers, palette and video memory at each shot, for test/greypic.c */
		vnbvga_t *v = c; FILE *s = fopen(getenv("VNB_STATE"), "wb");
		vnbvga_flat_sync(v);
		if (s) { fwrite(v->sr, 1, sizeof v->sr + sizeof v->gr + sizeof v->cr + sizeof v->ar, s); putc(v->ar_index, s); putc(v->dac_mask, s); fwrite(v->dac, 1, 768, s); fwrite(v->vbe, 2, 11, s); fwrite(&v->vbe_start, 4, 1, s); fwrite(v->vram, 1, VNBVGA_VRAM, s); fclose(s); }
	}
	vnbvga_render_rgb(c, (uint32_t *)colour, cw, ch, cw * 4);
	FILE *o = f ? fopen(f, "wb") : NULL;
	if (o) {
		fprintf(o, "P5\n800 600\n255\n");
		for (int i = 0; i < 480000; i++) putc(panel[i / 8] >> (7 - (i & 7)) & 1 ? 255 : 0, o);
		fclose(o);
	}
	return 1;
}
void video_ref_init(video_if *vi, uint8_t *vram, int vram_size, uint8_t *fb, int width, int height)
{
	static vnbvga_t v;
	video_vnb_init(vi, &v, vram, vram_size, panel, 800, 600, 100, ticks);
	if (getenv("VNB_OPT")) v.opt = atoi(getenv("VNB_OPT"));
	vi->draw = draw_both;
	static uint8_t flat[65536] __attribute__((aligned(4)));
#ifdef VNB_FLAT_STAT
	flat_test = getenv("VNB_FLAT") ? atoi(getenv("VNB_FLAT")) : 0;
#endif
	if (!getenv("VNB_FLAT") || atoi(getenv("VNB_FLAT"))) video_vnb_flat(flat);
	colour = fb; cw = width; ch = height;
}
#endif
