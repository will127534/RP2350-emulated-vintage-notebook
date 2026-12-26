/* the start-up screen drawn on a PC: splashtest <state> <files> <used> <out.pbm> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "boot_splash.h"
int main(int n, char **a)
{
        static unsigned char fb[800 * 600 / 8];
        struct boot_splash_status st = { .psram_bytes = 16u << 20, .flash_bytes = 15990784, .disc_bytes = 15728640, .rom_bytes = 262144,
                .mac_ram_bytes = 8u << 20, .usb_hid_mounts = 0, .usb_msc_present = 0, .elapsed_ms = 1300, .frame_counter = 7, .stage_label = "LAUNCHING MAC",
                .sd_state = atoi(a[1]), .sd_files = atoi(a[2]), .sd_used = atoi(a[3]), .sd_name = { "SD Apps.img", "Bad Apple 512x384.img" } };
        boot_splash_render(fb, 800, 600, &st);
        FILE *f = fopen(a[4], "wb"); fprintf(f, "P4\n800 600\n"); fwrite(fb, 1, sizeof fb, f); fclose(f);
        return 0;
}
