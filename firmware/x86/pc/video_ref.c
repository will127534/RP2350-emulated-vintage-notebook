/* video_ref.c : see video_ref.h. Only this file and the build script know tiny386's VGA. */
#include <string.h>
#include "vga.h"
#include "video_ref.h"

static VGAState *vga;
static int due;
static uint8_t pr(void *c, int p) { (void)c; return vga_ioport_read(vga, p); }
static void pw(void *c, int p, uint8_t v) { (void)c; vga_ioport_write(vga, p, v); }
static uint16_t vr(void *c, int p) { (void)c; return vbe_read(vga, p - 0x1ce); }
static void vw(void *c, int p, uint16_t v) { (void)c; vbe_write(vga, p - 0x1ce, v); }
#define IN(a) ((a) >= 0xa0000 && (a) < 0xc0000)
static uint8_t r8(void *c, uint32_t a) { (void)c; return IN(a) ? vga_mem_read(vga, a - 0xa0000) : 0xff; }
static uint16_t r16(void *c, uint32_t a) { return r8(c, a) | r8(c, a + 1) << 8; }
static uint32_t r32(void *c, uint32_t a) { return r16(c, a) | (uint32_t)r16(c, a + 2) << 16; }
static void w8(void *c, uint32_t a, uint8_t v) { (void)c; if (IN(a)) vga_mem_write(vga, a - 0xa0000, v); }
static void w16(void *c, uint32_t a, uint16_t v) { (void)c; if (IN(a)) vga_mem_write16(vga, a - 0xa0000, v); }
static void w32(void *c, uint32_t a, uint32_t v) { (void)c; if (IN(a)) vga_mem_write32(vga, a - 0xa0000, v); }
static bool ws(void *c, uint32_t a, uint8_t *b, int n) { (void)c; return IN(a) ? vga_mem_write_string(vga, a - 0xa0000, b, n) : false; }
static void poll(void *c, uint32_t us) { (void)c; (void)us; if (vga_step(vga)) due = 1; }
static void nothing(void *o, int x, int y, int w, int h) { (void)o; (void)x; (void)y; (void)w; (void)h; }
static int draw(void *c, int full) { (void)c; if (!due && !full) return 0; due = 0; vga_refresh(vga, nothing, NULL, full); return 1; }

void video_ref_init(video_if *v, uint8_t *vram, int vram_size, uint8_t *fb, int width, int height)
{
	vga = vga_init((char *)vram, vram_size, fb, width, height);
	*v = (video_if){ .ctx = vga, .port_read = pr, .port_write = pw, .vbe_read16 = vr, .vbe_write16 = vw, .mem_read8 = r8, .mem_read16 = r16, .mem_read32 = r32,
		.mem_write8 = w8, .mem_write16 = w16, .mem_write32 = w32, .mem_write_string = ws, .poll = poll, .draw = draw };
}
