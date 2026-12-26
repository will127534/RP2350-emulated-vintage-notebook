/* Where the Mac volume sits inside a disk image file, for the usual kinds of file:
 *   - a bare volume (.img / .dsk / .hfs made by most tools and emulators, Mini vMac, Basilisk II "hardfile"): from byte 0
 *   - Disk Copy 4.2 (.img / .image / .dc42): after its 84-byte header
 *   - a whole hard disk with an Apple partition map (.hda / .img from SCSI emulators): the first Apple_HFS partition
 * The emulator's disk driver shows one volume per drive, so that part of the file is what the drive becomes.
 * No hardware in here: it is also built into a test on the bring-up Pi. */
#include <stdint.h>
#include <string.h>
#include "disk_image_layout.h"

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

/* HFS ('BD') or MFS (0xD2D7) master directory block, 1024 bytes into a volume */
static int volume_at(disk_image_read_fn rd, void *ctx, uint64_t file_size, uint64_t start, uint8_t *blk)
{
        uint32_t sig;

        if (start + 2048 > file_size || rd(ctx, start + 1024, blk, 512))
                return 0;
        sig = be16(blk);
        return sig == 0x4244 || sig == 0xd2d7;
}

int disk_image_layout(disk_image_read_fn rd, void *ctx, uint64_t file_size, uint64_t *offset, uint64_t *size)
{
        uint8_t blk[512];

        if (file_size < 4096)
                return DISK_IMAGE_UNKNOWN;

        /* An Apple partition map: block 0 'ER' (not always written), entries 'PM' from block 1 */
        if (!rd(ctx, 512, blk, 512) && be16(blk) == 0x504d) {
                uint32_t count = be32(blk + 4);

                if (count > 64)
                        count = 64;
                for (uint32_t i = 0; i < count; i++) {
                        if (rd(ctx, 512ull * (1 + i), blk, 512) || be16(blk) != 0x504d)
                                break;
                        if (!strncmp((const char *)blk + 48, "Apple_HFS", 32)) {
                                uint64_t start = 512ull * be32(blk + 8), len = 512ull * be32(blk + 12);
                                uint8_t mdb[512];

                                if (start + len > file_size)
                                        len = file_size > start ? file_size - start : 0;
                                if (len >= 4096 && volume_at(rd, ctx, file_size, start, mdb)) {
                                        *offset = start;
                                        *size = len & ~511ull;
                                        return DISK_IMAGE_PARTITION;
                                }
                        }
                }
        }

        /* Disk Copy 4.2: name length <= 63, data size at 0x40, 0x0100 at 0x52, then the volume */
        if (!rd(ctx, 0, blk, 512) && blk[0] <= 63 && be16(blk + 0x52) == 0x0100) {
                uint64_t len = be32(blk + 0x40);
                uint8_t mdb[512];

                if (len >= 4096 && 84 + len <= file_size && volume_at(rd, ctx, file_size, 84, mdb)) {
                        *offset = 84;
                        *size = len & ~511ull;
                        return DISK_IMAGE_DISKCOPY;
                }
        }

        if (volume_at(rd, ctx, file_size, 0, blk)) {
                *offset = 0;
                *size = file_size & ~511ull;
                return DISK_IMAGE_BARE;
        }
        return DISK_IMAGE_UNKNOWN;
}
