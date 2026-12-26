/* memwin.h: between a device whose memory the guest writes byte by byte and the CPU core (vnb386_ext.h, vnb386_win()).
 * While len is not 0, a byte v written at the physical address pa + i (i < len) means no more than
 *	`size' bytes of the value v, at host + (i << shift)	and	dirty[i >> dshift] = 1
 * and the core may do that itself instead of calling iomem_write8. The device keeps the struct and changes it when its registers change
 * (it does so inside a port write, never while the core is in a memory access). The core reads it at every such write. */
#ifndef MEMWIN_H
#define MEMWIN_H
#include <stdint.h>
typedef struct {
	uint32_t pa, len;
	uint8_t *host;
	volatile uint8_t *dirty;
	uint8_t shift, dshift, size;	/* size: 1, 2 or 4 */
} memwin_t;
#endif
