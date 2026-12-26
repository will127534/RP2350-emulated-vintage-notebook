/* Disk image files on the microSD card as extra Mac disks: see src/sd_disks.c */
#ifndef SD_DISKS_H
#define SD_DISKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Once, before the Mac starts. builtin = the disk image in flash (only for the "copy it to the card" test command). */
void sd_disks_init(const uint8_t *builtin, size_t builtin_size);
/* Often, from the core that runs the Mac: watches the card and the Mac's ejects. */
void sd_disks_poll(void);

/* A look at the card for the start-up screen, before the Mac starts and from the core that will run it (the card's
 * driver ties its interrupt to the core that uses it first). Mounts, counts the disk image files, lets go again. */
enum { SD_BOOT_UNKNOWN, SD_BOOT_CHECKING, SD_BOOT_NONE, SD_BOOT_UNREADABLE, SD_BOOT_OK };
extern volatile struct sd_disks_boot {
        uint32_t state;         /* SD_BOOT_* */
        uint32_t files;         /* disk image files in the card's top folder */
        uint32_t used;          /* how many of them the Mac gets as disks (it has two drives for the card) */
        char name[2][40];       /* those, in the order of their drives */
} sd_disks_boot;
void sd_disks_peek(void);

/* The start of a small file in the card's top folder, from the Mac's core: bytes read (at most room), -1 = no card or file. */
int sd_disks_read_small(const char *name, uint8_t *buf, unsigned int room);

/* The card handed to a computer as a USB drive (src/usb_msc_sd.c). The other core sets sd_disks_export_request to 1; the
 * next sd_disks_poll() closes the image files, unmounts the card and sets sd_disks_status.exported. From then until the
 * request goes back to 0 only these touch the card, from the core that runs USB: */
extern volatile uint32_t sd_disks_export_request;
bool sd_disks_exported(void);
uint32_t sd_export_blocks(void);                /* card size in 512-byte blocks; 0: no card, or not exported */
bool sd_export_read(uint32_t lba, uint8_t *dst, uint32_t blocks);
bool sd_export_write(uint32_t lba, const uint8_t *src, uint32_t blocks);
bool sd_export_flush(void);                     /* write out the blocks gathered so far */
void sd_export_idle(void);                      /* often: the same, 0.1 s after the last write */

#endif
