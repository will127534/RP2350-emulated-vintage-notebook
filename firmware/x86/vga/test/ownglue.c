/* ownglue.c: tiny386's vga.h on top of vnbvga, so that the reference PC runs with our VGA (refown, built from refrec.c). A
 * "frame" writes own/<name>.pgm (the 1-bit picture, kept up to date) and own/<name>.ppm (in colour). */
#include <stdlib.h>
#include <string.h>
#include "refglue.h"
#include "pci.h"
#include "../vnbvga.h"
uint32_t get_uticks();
struct VGAState { vnbvga_t v; uint8_t *fb; int w, h; uint32_t last; uint8_t bits[60000]; };
FILE *vlog; long (*cyc_hook)(void); long last_cyc; uint32_t last_us;
static uint32_t clk(void *a) { (void)a; return get_uticks(); }
VGAState *vga_init(char *ram, int size, uint8_t *fb, int w, int h)
{
	VGAState *s = calloc(1, sizeof *s);
	vnbvga_init(&s->v, (uint8_t *)ram, size);
	vnbvga_set_clock(&s->v, clk, 0);
	s->fb = fb; s->w = w; s->h = h;
	return s;
}
void vga_set_force_8dm(VGAState *s, int v) { (void)s; (void)v; }
int vga_step(VGAState *s) { uint32_t t = get_uticks(); if (t - s->last < 16667) return 0; s->last = t; return 1; }
void vga_refresh(VGAState *s, SimpleFBDrawFunc *f, void *o, int full) { (void)f; (void)o; (void)full; vnbvga_render_1bpp(&s->v, s->bits, 800, 600, 100); }
void vga_ioport_write(VGAState *s, uint32_t a, uint32_t v) { vnbvga_out(&s->v, a, v); }
uint32_t vga_ioport_read(VGAState *s, uint32_t a) { return vnbvga_in(&s->v, a); }
void vbe_write(VGAState *s, uint32_t o, uint32_t v) { vnbvga_vbe_out(&s->v, 0x1ce + o, v); }
uint32_t vbe_read(VGAState *s, uint32_t o) { if (getenv("NOVBE")) return 0xffff; return vnbvga_vbe_in(&s->v, 0x1ce + o); }
void vga_mem_write(VGAState *s, uint32_t a, uint8_t v) { vnbvga_mem_write(&s->v, 0xa0000 + a, v); }
void vga_mem_write16(VGAState *s, uint32_t a, uint16_t v) { vnbvga_mem_write16(&s->v, 0xa0000 + a, v); }
void vga_mem_write32(VGAState *s, uint32_t a, uint32_t v) { vnbvga_mem_write32(&s->v, 0xa0000 + a, v); }
bool vga_mem_write_string(VGAState *s, uint32_t a, uint8_t *b, int n) { vnbvga_mem_write_run(&s->v, 0xa0000 + a, b, n); return true; }
uint8_t vga_mem_read(VGAState *s, uint32_t a) { return vnbvga_mem_read(&s->v, 0xa0000 + a); }
PCIDevice *vga_pci_init(VGAState *s, PCIBus *b, void *o, void (*f)(void *, int, uint32_t, bool))
{ (void)s; (void)o; (void)f; return pci_register_device(b, "VGA", -1, 0x1234, 0x1111, 0, 0x0300); }
void log_start(VGAState *s, const char *n) { (void)s; (void)n; }
void log_frame(VGAState *s, const uint8_t *fb, const char *name)
{
	char f[99]; FILE *o; (void)fb;
	vnbvga_render_1bpp(&s->v, s->bits, 800, 600, 100);
	snprintf(f, sizeof f, "own/o_%s.pgm", name);
	if ((o = fopen(f, "wb"))) { fprintf(o, "P5\n800 600\n255\n"); for (int i = 0; i < 480000; i++) putc(s->bits[i / 8] >> (7 - (i & 7)) & 1 ? 255 : 0, o); fclose(o); }
	vnbvga_render_rgb(&s->v, (uint32_t *)s->fb, 800, 600, 3200);
	snprintf(f, sizeof f, "own/c_%s.ppm", name);
	if ((o = fopen(f, "wb"))) { uint32_t *p = (uint32_t *)s->fb; fprintf(o, "P6\n800 600\n255\n"); for (int i = 0; i < 480000; i++) { putc(p[i] >> 16, o); putc(p[i] >> 8, o); putc(p[i], o); } fclose(o); }
}
