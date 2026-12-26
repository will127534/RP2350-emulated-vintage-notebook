/* video_if.h : what the machine needs from a VGA. One struct of functions, filled in by whoever provides the VGA
 * (../vga through video_vnb.c; video_ref.c, tiny386's VGA, in pcbench as built by build.sh).
 *
 * The memory functions have exactly the signatures of the CPU_CB iomem_* callbacks and get the FULL physical address
 * (0xA0000-0xBFFFF, and also anything from 0xE0000000 up, which must read as ones and ignore writes). The machine puts
 * them straight into CPU_CB, so a store to the screen goes from the CPU to the VGA with nothing between. */
#ifndef VNB_VIDEO_IF_H
#define VNB_VIDEO_IF_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
	void *ctx;				/* first argument of everything below */
	/* ports 3B0h-3DFh, bytes; write16 (index and data at once) may be NULL: then two byte writes are made */
	uint8_t (*port_read)(void *ctx, int port);
	void (*port_write)(void *ctx, int port, uint8_t val);
	void (*port_write16)(void *ctx, int port, uint16_t val);
	/* ports 1CEh/1CFh (Bochs VBE), 16 bits; NULL = not there. The SeaBIOS VGA BIOS built for
	 * tiny386 refuses to start without them */
	uint16_t (*vbe_read16)(void *ctx, int port);
	void (*vbe_write16)(void *ctx, int port, uint16_t val);
	/* memory; mem_write_string (rep movs / rep stos blocks; false = not taken, the CPU goes on one by one) may be NULL */
	uint8_t (*mem_read8)(void *ctx, uint32_t addr);
	uint16_t (*mem_read16)(void *ctx, uint32_t addr);
	uint32_t (*mem_read32)(void *ctx, uint32_t addr);
	void (*mem_write8)(void *ctx, uint32_t addr, uint8_t val);
	void (*mem_write16)(void *ctx, uint32_t addr, uint16_t val);
	void (*mem_write32)(void *ctx, uint32_t addr, uint32_t val);
	bool (*mem_write_string)(void *ctx, uint32_t addr, uint8_t *buf, int len);
	/* called about once a run slice with the time; may be NULL */
	void (*poll)(void *ctx, uint32_t now_us);
	/* May be NULL. Called once, when the CPU is there and can do it: with map(cpu, pa, len, host) the VGA may from then on tell the CPU that the
	 * physical addresses pa .. pa + len - 1 (whole pages) are plain memory at host for now, with no calls of the functions above
	 * from the CPU; len = 0: no more. The functions above must stay right all the same: the BIOS uses them. */
	void (*set_direct)(void *ctx, void (*map)(void *cpu, uint32_t pa, uint32_t len, uint8_t *host), void *cpu);
	const void *win;			/* the CPU's own bytes (../cpu/memwin.h), or NULL */
	/* For the front-end only, the machine never calls it: bring the front-end's own frame buffer up to date.
	 * full = redraw everything. Returns 1 if something was drawn. */
	int (*draw)(void *ctx, int full);
} video_if;
#endif
