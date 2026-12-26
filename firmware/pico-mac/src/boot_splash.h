#ifndef BOOT_SPLASH_H
#define BOOT_SPLASH_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct boot_splash_status {
    uint32_t psram_bytes;
    uint32_t flash_bytes;       /* Total firmware+disc flash footprint. */
    uint32_t disc_bytes;
    uint32_t rom_bytes;
    uint32_t mac_ram_bytes;
    uint32_t usb_hid_mounts;    /* Count of HID devices mounted so far. */
    bool     usb_msc_present;
    uint32_t elapsed_ms;        /* Time since boot start. */
    uint32_t frame_counter;     /* Monotonic; drives the animation. */
    const char *stage_label;    /* Short human-readable stage (e.g. "WAITING FOR USB"). */
    /* The microSD card (notebook): 0 = no line, 1 checking, 2 no card, 3 card not readable, 4 readable. */
    uint32_t sd_state;
    uint32_t sd_files;          /* disk image files on it */
    uint32_t sd_used;           /* how many of them become Mac disks */
    const char *sd_name[2];     /* their file names */
};

void boot_splash_render(void *framebuffer, int width, int height,
                        const struct boot_splash_status *st);

#ifdef __cplusplus
}
#endif

#endif
