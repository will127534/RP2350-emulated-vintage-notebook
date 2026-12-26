/* refglue.c: see refglue.h. With -DREC the functions the PC calls also write the log. */
#ifdef REC
#define vga_step ref_vga_step
#define vga_ioport_write ref_ioport_write
#define vga_ioport_read ref_ioport_read
#define vga_mem_write ref_mem_write
#define vga_mem_write16 ref_mem_write16
#define vga_mem_write32 ref_mem_write32
#define vga_mem_write_string ref_mem_write_string
#define vga_mem_read ref_mem_read
#define vbe_write ref_vbe_write
#define vbe_read ref_vbe_read
#endif
#include "vga.c"
#undef vga_ioport_write
#undef vga_ioport_read
#undef vga_mem_write
#undef vga_mem_write16
#undef vga_mem_write32
#undef vga_mem_write_string
#undef vga_mem_read
#undef vbe_write
#undef vbe_read
#undef vga_step
#include "refglue.h"

FILE *vlog;
void ref_get(VGAState *s, snap_t *t)
{
	memset(t, 0, sizeof *t);
	t->sr_index = s->sr_index; t->gr_index = s->gr_index; t->cr_index = s->cr_index; t->ar_index = s->ar_index; t->ar_flip = s->ar_flip_flop;
	t->msr = s->msr; t->fcr = s->fcr; t->dac_mask = s->dac_mask; t->dac_state = s->dac_state; t->dac_sub = s->dac_sub_index;
	t->dac_rd = s->dac_read_index; t->dac_wr = s->dac_write_index; memcpy(t->dac_tmp, s->dac_cache, 3);
	memcpy(t->sr, s->sr, 8); memcpy(t->gr, s->gr, 16); memcpy(t->cr, s->cr, 25); memcpy(t->ar, s->ar, 21); memcpy(t->dac, s->palette, 768);
	t->vbe_index = s->vbe_index; memcpy(t->vbe, s->vbe_regs, 22); t->vbe_start = s->vbe_start_addr; t->latch = s->latch;
}
void ref_set(VGAState *s, const snap_t *t)
{
	s->sr_index = t->sr_index; s->gr_index = t->gr_index; s->cr_index = t->cr_index; s->ar_index = t->ar_index; s->ar_flip_flop = t->ar_flip;
	s->msr = t->msr; s->fcr = t->fcr; s->dac_mask = t->dac_mask; s->dac_state = t->dac_state; s->dac_sub_index = t->dac_sub;
	s->dac_read_index = t->dac_rd; s->dac_write_index = t->dac_wr; memcpy(s->dac_cache, t->dac_tmp, 3);
	memcpy(s->sr, t->sr, 8); memcpy(s->gr, t->gr, 16); memcpy(s->cr, t->cr, 25); memcpy(s->ar, t->ar, 21); memcpy(s->palette, t->dac, 768);
	s->vbe_index = t->vbe_index; memcpy(s->vbe_regs, t->vbe, 22); s->vbe_start_addr = t->vbe_start; s->latch = t->latch;
	vbe_fixup_regs(s);
}
uint8_t *ref_vram(VGAState *s) { return s->vga_ram; }
static void nodraw(void *o, int x, int y, int w, int h) { (void)o; (void)x; (void)y; (void)w; (void)h; }
void ref_phase(VGAState *s, int *c, int *b) { *c = s->cursor_visible_phase; *b = s->blink_visible; }
void ref_frame(VGAState *s, int cursor, int blink)
{
	vga_refresh(s, nodraw, 0, 1);		/* takes in a change of mode, which resets the blink clock */
	s->cursor_visible_phase = cursor; s->blink_visible = blink;
	s->cursor_blink_time = get_uticks() + 1000000;
	simplefb_clear(s->fb_dev);
	vga_refresh(s, nodraw, 0, 1);
}
uint64_t hash64(const void *p, size_t n)
{
	const uint32_t *w = p; uint64_t h = 1469598103934665603ull;
	for (n /= 4; n--; ) h = (h ^ *w++) * 1099511628211ull;
	return h;
}

#ifdef REC
long (*cyc_hook)(void); long last_cyc; uint32_t last_us;
static void seen(void) { last_us = get_uticks(); if (cyc_hook) last_cyc = cyc_hook(); }
static void b(uint32_t v, int n) { while (n--) { putc(v & 255, vlog); v >>= 8; } }
void vga_ioport_write(VGAState *s, uint32_t a, uint32_t v) { if (vlog) { b(L_OUT, 1); b(a - 0x3b0, 1); b(v, 1); } ref_ioport_write(s, a, v & 255); }
uint32_t vga_ioport_read(VGAState *s, uint32_t a) { uint32_t v = ref_ioport_read(s, a); if (vlog) { b(L_IN, 1); b(a - 0x3b0, 1); b(v, 1); } return v; }
void vga_mem_write(VGAState *s, uint32_t a, uint8_t v) { seen(); if (vlog) { b(L_W8, 1); b(a, 3); b(v, 1); } ref_mem_write(s, a, v); }
void vga_mem_write16(VGAState *s, uint32_t a, uint16_t v) { seen(); if (vlog) { b(L_W16, 1); b(a, 3); b(v, 2); } ref_mem_write16(s, a, v); }
void vga_mem_write32(VGAState *s, uint32_t a, uint32_t v) { seen(); if (vlog) { b(L_W32, 1); b(a, 3); b(v, 4); } ref_mem_write32(s, a, v); }
bool vga_mem_write_string(VGAState *s, uint32_t a, uint8_t *p, int n)
{
	seen();
	bool r = ref_mem_write_string(s, a, p, n);
	if (vlog && r) { b(L_WS, 1); b(a, 3); b(n, 2); fwrite(p, 1, n, vlog); }
	return r;		/* false: the CPU goes on byte by byte, and those are logged */
}
uint8_t vga_mem_read(VGAState *s, uint32_t a) { uint8_t v = ref_mem_read(s, a); if (vlog) { b(L_R8, 1); b(a, 3); b(v, 1); } return v; }
void vbe_write(VGAState *s, uint32_t o, uint32_t v) { if (vlog) { b(L_VOUT, 1); b(o, 1); b(v, 2); } ref_vbe_write(s, o, v); }
uint32_t vbe_read(VGAState *s, uint32_t o) { uint32_t v = ref_vbe_read(s, o); if (vlog) { b(L_VIN, 1); b(o, 1); b(v, 2); } return v; }
int vga_step(VGAState *s) { int r = ref_vga_step(s); if (r && vlog) b(L_TICK, 1); return r; }
void log_start(VGAState *s, const char *name)
{
	snap_t t;
	if (vlog) fclose(vlog);
	vlog = 0;
	if (!name || !(vlog = fopen(name, "wb"))) return;
	ref_get(s, &t);
	b(L_SNAP, 1); fwrite(&t, sizeof t, 1, vlog); fwrite(s->vga_ram, 1, 0x40000, vlog);
}
void log_frame(VGAState *s, const uint8_t *fb, const char *name)
{
	int c, bl; char nm[16] = { 0 }; uint64_t h;
	if (!vlog) return;
	ref_phase(s, &c, &bl);
	ref_frame(s, c, bl);
	h = hash64(fb, 800 * 600 * 4);
	strncpy(nm, name, 15);
	b(L_FRAME, 1); b(c, 1); b(bl, 1); fwrite(&h, 8, 1, vlog); fwrite(nm, 16, 1, vlog);
	fflush(vlog);
}
#endif
