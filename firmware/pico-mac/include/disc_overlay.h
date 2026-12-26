#ifndef DISC_OVERLAY_H
#define DISC_OVERLAY_H
#include <stddef.h>
#include <stdint.h>
/* Session writes for the read-only flash disc: changed 512-byte sectors live in spare PSRAM until the next restart. */
void disc_overlay_init(const uint8_t *image, size_t image_bytes, uint8_t *mem, size_t mem_bytes);
int disc_overlay_read(void *ctx, uint8_t *data, unsigned int offset, unsigned int len);
int disc_overlay_write(void *ctx, uint8_t *data, unsigned int offset, unsigned int len);
#endif
