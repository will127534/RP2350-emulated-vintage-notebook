/* Copy-on-write sectors over the embedded flash disc image. Used from the umac core only. */
#include <stdio.h>
#include <string.h>
#include "disc_overlay.h"

#define SEC 512u
static const uint8_t *img;
static size_t img_bytes;
static uint16_t *map;           /* sector -> slot + 1, 0 = still in flash */
static uint8_t *slots;
static uint32_t nslots, used;
static int full_logged;

void disc_overlay_init(const uint8_t *image, size_t image_bytes, uint8_t *mem, size_t mem_bytes)
{
        size_t mb = ((image_bytes + SEC - 1) / SEC * sizeof(uint16_t) + SEC - 1) & ~(size_t)(SEC - 1);

        img = image;
        img_bytes = image_bytes;
        used = nslots = 0;
        if (!mem || mem_bytes < mb + SEC)
                return;
        map = (uint16_t *)mem;
        memset(map, 0, mb);
        slots = mem + mb;
        nslots = (mem_bytes - mb) / SEC;
        if (nslots > 65534)
                nslots = 65534;
        printf("Disc overlay: %u KB of session writes\n", (unsigned)(nslots / 2));
}

int disc_overlay_read(void *ctx, uint8_t *data, unsigned int offset, unsigned int len)
{
        unsigned int n = len;

        (void)ctx;
        if (offset + len > img_bytes || offset + len < offset)
                return -1;
        while (n) {
                unsigned int s = offset / SEC, o = offset % SEC, k = SEC - o;
                if (k > n)
                        k = n;
                memcpy(data, nslots && map[s] ? slots + (map[s] - 1u) * SEC + o : img + offset, k);
                data += k;
                offset += k;
                n -= k;
        }
        return (int)len;
}

int disc_overlay_write(void *ctx, uint8_t *data, unsigned int offset, unsigned int len)
{
        unsigned int n = len;

        (void)ctx;
        if (offset + len > img_bytes || offset + len < offset)
                return -1;
        if (!nslots)
                return (int)len;        /* as before: pretend, so Finder does not call the disc locked */
        while (n) {
                unsigned int s = offset / SEC, o = offset % SEC, k = SEC - o;
                if (k > n)
                        k = n;
                if (!map[s]) {
                        if (used >= nslots) {
                                if (!full_logged++)
                                        printf("Disc overlay full\n");
                                return -1;
                        }
                        if (k < SEC)
                                memcpy(slots + used * SEC, img + s * SEC, SEC);
                        map[s] = (uint16_t)++used;
                }
                memcpy(slots + (map[s] - 1u) * SEC + o, data, k);
                data += k;
                offset += k;
                n -= k;
        }
        return (int)len;
}
