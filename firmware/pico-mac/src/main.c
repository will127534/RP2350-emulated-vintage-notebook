/* pico-umac
 *
 * Main loop to initialise umac, and run main event loop (piping
 * keyboard/mouse events in).
 *
 * Copyright 2024 Matt Evans
 *
 * Permission is hereby granted, free of charge, to any person
 * obtaining a copy of this software and associated documentation files
 * (the "Software"), to deal in the Software without restriction,
 * including without limitation the rights to use, copy, modify, merge,
 * publish, distribute, sublicense, and/or sell copies of the Software,
 * and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
 * BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
 * ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <stdio.h>
#include <inttypes.h>
#include <ctype.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "hardware/vreg.h"
#include "hardware/structs/powman.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "pico/time.h"
#include "host/hcd.h"
#include "tusb.h"
#include "audio.h"
#include "hw.h"
#include "video.h"
#include "boot_splash.h"
#include "kbd.h"
#include "hid.h"
#if defined(VINTAGE_NOTEBOOK_RP2350B)
#include "hardware/i2c.h"
#include "rv3028.h"
#include "kbd_i2c.h"
#include "wifi_link.h"
#include "disc_overlay.h"
#include "trackpad.h"
#include "power_monitor.h"
#endif

#ifndef PICO_UMAC_SYS_CLOCK_KHZ
#define PICO_UMAC_SYS_CLOCK_KHZ 200000u
#endif

#ifndef PICO_UMAC_FLASH_TARGET_SCK_HZ
#define PICO_UMAC_FLASH_TARGET_SCK_HZ 100000000u
#endif

#ifndef PICO_UMAC_VREG_VOLTAGE
#define PICO_UMAC_VREG_VOLTAGE VREG_VOLTAGE_1_10
#endif

#ifndef PICO_UMAC_PSRAM_STRESS_BOOT
#define PICO_UMAC_PSRAM_STRESS_BOOT 0
#endif

#ifndef PICO_UMAC_PSRAM_STRESS_BOOT_MS
#define PICO_UMAC_PSRAM_STRESS_BOOT_MS 30000u
#endif

#define MAC_VTICK_HZ             60u
#define MAC_VTICK_US_NUM         1000000u
#define MAC_VTICK_US_BASE        (MAC_VTICK_US_NUM / MAC_VTICK_HZ)
#define MAC_VTICK_US_REM         (MAC_VTICK_US_NUM % MAC_VTICK_HZ)

#if PICO_UMAC_USE_USB_CDC_CONSOLE
#include "usb_cdc_stdio.h"
#endif

#include "umac.h"
#include "m68k.h"
#include "keymap.h"

#if USE_PSRAM
#include "rp2_psram.h"
#endif

#if USE_SD || USE_USB_MSC_STORAGE
#include "f_util.h"
#include "ff.h"
#endif

#if USE_SD
#include "rtc.h"
#include "hw_config.h"
#endif

#if USE_USB_MSC_STORAGE
#include "usb_msc_storage.h"
#endif

#if USE_SD_DISKS
#include "sd_disks.h"
#endif

////////////////////////////////////////////////////////////////////////////////
// Imports and data

extern void     hid_app_task(void);
#if defined(VINTAGE_NOTEBOOK_RP2350B)
extern void kbd_dfu_mount(uint8_t dev_addr);
extern void kbd_dfu_umount(uint8_t dev_addr);
extern void kbd_dfu_task(void);
#endif

extern volatile uint32_t hid_mount_count;
extern volatile uint32_t hid_report_count;

// Mac binary data:  disc and ROM images
#ifdef UMAC_PB100
#include "pb100.h"
#if PB_WIDTH != DISP_WIDTH || PB_HEIGHT != DISP_HEIGHT
#error "PowerBook build: PB_WIDTH x PB_HEIGHT and the firmware's DISP_WIDTH x DISP_HEIGHT must be the same"
#endif
#endif
static const uint8_t umac_disc[] = {
#include "umac-disc.h"
};
static const uint8_t umac_rom[] = {
#include "umac-rom.h"
};

#if USE_PSRAM
static uint8_t *umac_ram = (uint8_t *)PSRAM_LOCATION;
static size_t detected_psram_size;
#else
static uint8_t umac_ram[RAM_SIZE];
#endif

#define MAC_PLUS_ROM_SIZE       (128 * 1024)

////////////////////////////////////////////////////////////////////////////////

typedef enum {
        USB_ROLE_NONE = 0,
        USB_ROLE_DEVICE,
        USB_ROLE_HOST,
} usb_role_t;

static usb_role_t usb_role = USB_ROLE_NONE;
static uint32_t last_hid_report_count;
static const bool force_usb_host = true;
static volatile uint32_t usb_attach_events;
static volatile uint32_t usb_remove_events;
static uint32_t usb_attach_events_logged;
static uint32_t usb_remove_events_logged;
static char uart_inject_line[96];
static size_t uart_inject_len;
static const bool runtime_diag = false;
volatile uint32_t debug_core1_stage;
volatile uint32_t debug_core1_loops;
volatile uint32_t debug_disc_setup_stage;

/* Guest-side overrun correlator.
 *
 * The Bad Apple player maintains its own overrun counter at
 * V_WORK_PTR + WORK_DIAG_OVERRUNS_OFF (16420 bytes). On every
 * poll_umac() entry we follow A5 → V_WORK_PTR → overrun counter, and
 * when the counter increments we log (V_TICK, V_FRAME_MOD, 68K PC) so
 * we can see WHERE in the video the player consistently overruns.
 * Expected to pinpoint the ~5-second periodic mod-4 event. Cheap:
 * ~6 PSRAM byte reads and one compare per poll_umac iteration. */
#define OVR_RING_LEN            16
#define WORK_DIAG_OVERRUNS_OFF  25636u  /* VIDEO_FRAME_SIZE_MAX 24576 + RAW_TAIL 1024 + DECODE_STATE_SIZE + 4 */
#define V_TICK_OFF_FROM_A5      (-48)   /* word */
#define V_FRAME_MOD_OFF_FROM_A5 (-50)   /* word */
#define V_WORK_PTR_OFF_FROM_A5  (-92)   /* long */
struct ovr_record {
        uint32_t serial;
        uint32_t pc;
        uint32_t a5;
        uint32_t wp;
        uint16_t v_tick;
        uint16_t v_frame_mod;
};
static volatile struct ovr_record ovr_ring[OVR_RING_LEN];
static volatile uint32_t ovr_idx = 0;
static volatile uint32_t ovr_total = 0;
static uint32_t ovr_prev_count = 0xFFFFFFFFu;
static int      ovr_prev_valid = 0;
/* Debug: how many poll_umac samples had a5/wp in range */
static volatile uint32_t ovr_dbg_polls = 0;
static volatile uint32_t ovr_dbg_a5_ok = 0;
static volatile uint32_t ovr_dbg_wp_ok = 0;
static volatile uint32_t ovr_dbg_last_a5 = 0;
static volatile uint32_t ovr_dbg_last_wp = 0;
static volatile uint32_t ovr_dbg_last_cnt = 0;

extern volatile uint32_t debug_video_init_stage;
extern volatile uint32_t debug_lcd_frames_sent;
extern volatile uint32_t debug_lcd_frames_skipped_busy;
extern volatile uint32_t debug_lcd_last_ack;

static int uart_inject_parse_button(const char *value, int *button)
{
        if (!strcmp(value, "down") || !strcmp(value, "1") ||
            !strcmp(value, "on")) {
                *button = 1;
                return 0;
        }
        if (!strcmp(value, "up") || !strcmp(value, "0") ||
            !strcmp(value, "off")) {
                *button = 0;
                return 0;
        }
        return -1;
}

static void uart_inject_handle_line(char *line)
{
        char *save = NULL;
        char *cmd;

        while (*line && isspace((unsigned char)*line))
                line++;
        if (!*line || *line == '#')
                return;

        cmd = strtok_r(line, " \t", &save);
        if (!cmd)
                return;

        if (!strcmp(cmd, "move")) {
                char *sx = strtok_r(NULL, " \t", &save);
                char *sy = strtok_r(NULL, " \t", &save);
                char *end = NULL;
                long dx;
                long dy;

                if (!sx || !sy) {
                        printf("INJECT ERR move needs dx dy\n");
                        return;
                }
                dx = strtol(sx, &end, 0);
                if (*sx == 0 || (end && *end)) {
                        printf("INJECT ERR bad dx '%s'\n", sx);
                        return;
                }
                dy = strtol(sy, &end, 0);
                if (*sy == 0 || (end && *end)) {
                        printf("INJECT ERR bad dy '%s'\n", sy);
                        return;
                }

                hid_mouse_inject_move((int)dx, (int)dy);
                printf("INJECT move %ld %ld\n", dx, dy);
                return;
        }

        if (!strcmp(cmd, "button")) {
                char *state = strtok_r(NULL, " \t", &save);
                int button = 0;

                if (!state || uart_inject_parse_button(state, &button)) {
                        printf("INJECT ERR button needs down/up\n");
                        return;
                }
                hid_mouse_inject_button(button);
                printf("INJECT button %s\n", button ? "down" : "up");
                return;
        }

        if (!strcmp(cmd, "key")) {
                char *scode = strtok_r(NULL, " \t", &save);
                char *state = strtok_r(NULL, " \t", &save);
                char *end = NULL;
                long hid_code;
                int pressed = 0;

                if (!scode || !state) {
                        printf("INJECT ERR key needs hidcode down/up\n");
                        return;
                }
                hid_code = strtol(scode, &end, 0);
                if (*scode == 0 || (end && *end) || hid_code < 0 || hid_code > 255) {
                        printf("INJECT ERR bad hidcode '%s'\n", scode);
                        return;
                }
                if (uart_inject_parse_button(state, &pressed)) {
                        printf("INJECT ERR key state needs down/up\n");
                        return;
                }
                if (!kbd_queue_push((uint8_t)hid_code, !!pressed)) {
                        printf("INJECT ERR key queue rejected code=%ld state=%d\n",
                               hid_code, pressed);
                        return;
                }
                printf("INJECT key %ld %s\n", hid_code,
                       pressed ? "down" : "up");
                return;
        }

        if (!strcmp(cmd, "alert")) {
                char *sid = strtok_r(NULL, " \t", &save);
                char *end = NULL;
                long alert_id;

                if (!sid) {
                        printf("INJECT ERR alert needs id\n");
                        return;
                }
                alert_id = strtol(sid, &end, 0);
                if (*sid == 0 || (end && *end) || alert_id < 0 || alert_id > 0xffff) {
                        printf("INJECT ERR bad alert id '%s'\n", sid);
                        return;
                }
                if (!audio_alert_start((uint16_t)alert_id)) {
                        printf("INJECT ERR alert unsupported %ld\n", alert_id);
                        return;
                }
                printf("INJECT alert %ld\n", alert_id);
                return;
        }

        if (!strcmp(cmd, "sound")) {
                printf("INJECT sound pcm=%08" PRIx32 " pabs=%" PRIu32
                       " pmin=%d pmax=%d dma=%08" PRIx32 " dabs=%" PRIu32
                       " dmin=%d dmax=%d dnon=%" PRIu32 "\n",
                       audio_debug_pcm_sig_get(),
                       audio_debug_pcm_abs_get(),
                       audio_debug_pcm_min_get(),
                       audio_debug_pcm_max_get(),
                       audio_debug_dma_sig_get(),
                       audio_debug_dma_abs_get(),
                       audio_debug_dma_min_get(),
                       audio_debug_dma_max_get(),
                       audio_debug_dma_nonzero_get());
                return;
        }

        if (!strcmp(cmd, "ping")) {
                printf("INJECT pong\n");
                return;
        }

        if (!strcmp(cmd, "ovr_reset")) {
                ovr_idx = 0;
                ovr_total = 0;
                ovr_prev_valid = 0;
                ovr_prev_count = 0;
                printf("INJECT ovr_reset ok\n");
                return;
        }

        if (!strcmp(cmd, "ovr_debug")) {
                printf("INJECT ovr_debug polls=%u a5_ok=%u wp_ok=%u last_a5=%06x last_wp=%06x last_cnt=%u\n",
                       (unsigned)ovr_dbg_polls,
                       (unsigned)ovr_dbg_a5_ok,
                       (unsigned)ovr_dbg_wp_ok,
                       (unsigned)ovr_dbg_last_a5,
                       (unsigned)ovr_dbg_last_wp,
                       (unsigned)ovr_dbg_last_cnt);
                return;
        }

        if (!strcmp(cmd, "ovr")) {
                uint32_t tot = ovr_total;
                uint32_t n = tot < OVR_RING_LEN ? tot : OVR_RING_LEN;
                printf("INJECT ovr total=%u ring=%u\n",
                       (unsigned)tot, (unsigned)n);
                for (uint32_t k = 0; k < n; k++) {
                        uint32_t slot = (ovr_idx - n + k) & (OVR_RING_LEN - 1);
                        const struct ovr_record *rec =
                                (const struct ovr_record *)&ovr_ring[slot];
                        printf("INJECT ovr_rec s=%u vt=%u fm=%u pc=%06x a5=%06x wp=%06x\n",
                               (unsigned)rec->serial,
                               (unsigned)rec->v_tick,
                               (unsigned)rec->v_frame_mod,
                               (unsigned)rec->pc,
                               (unsigned)rec->a5,
                               (unsigned)rec->wp);
                }
                return;
        }


        if (!strcmp(cmd, "moveto")) {
                /* Absolute cursor teleport via low-mem MTemp (0x828) */
                char *sx = strtok_r(NULL, " \t", &save);
                char *sy = strtok_r(NULL, " \t", &save);
                long tx, ty;
                char *end = NULL;
                if (!sx || !sy) {
                        printf("INJECT ERR moveto needs x y\n");
                        return;
                }
                tx = strtol(sx, &end, 0);
                if (*sx == 0 || (end && *end)) {
                        printf("INJECT ERR bad x '%s'\n", sx);
                        return;
                }
                ty = strtol(sy, &end, 0);
                if (*sy == 0 || (end && *end)) {
                        printf("INJECT ERR bad y '%s'\n", sy);
                        return;
                }
                {
                        uint8_t *ram = ram_get_base();
                        int cx = (int)(int16_t)((ram[0x82a]<<8)|ram[0x82b]);
                        int cy = (int)(int16_t)((ram[0x828]<<8)|ram[0x829]);
                        /* hid_mouse_inject_move uses HID convention
                         * (positive dy = down). main loop negates dy
                         * before passing to umac_mouse (which uses
                         * "positive up"). So from our absolute target
                         * we want HID dy = ty - cy. */
                        int dx = (int)tx - cx;
                        int dy = (int)ty - cy;
                        hid_mouse_inject_move(dx, dy);
                        printf("INJECT moveto %ld %ld (from %d %d, dx=%d dy=%d)\n",
                               tx, ty, cx, cy, dx, dy);
                }
                return;
        }

        if (!strcmp(cmd, "click")) {
                /* Convenience: a single down+up click at the current cursor. */
                hid_mouse_inject_button(1);
                sleep_ms(40);
                hid_mouse_inject_button(0);
                printf("INJECT click\n");
                return;
        }

        if (!strcmp(cmd, "dblclick")) {
                /* Leave the two click pairs in mouse_pending_button; HID
                 * consume runs at ~60 Hz, giving Finder enough gap
                 * between the up-down transitions to latch a double
                 * click. Spacing the calls by sleep_ms() matches the
                 * classic Mac's 500 ms DoubleTime default with margin. */
                hid_mouse_inject_button(1);
                sleep_ms(60);
                hid_mouse_inject_button(0);
                sleep_ms(60);
                hid_mouse_inject_button(1);
                sleep_ms(60);
                hid_mouse_inject_button(0);
                printf("INJECT dblclick\n");
                return;
        }

        if (!strcmp(cmd, "regs")) {
                uint32_t pc = m68k_get_reg(NULL, M68K_REG_PC);
                uint32_t sr = m68k_get_reg(NULL, M68K_REG_SR);
                uint32_t a5 = m68k_get_reg(NULL, M68K_REG_A5);
                uint32_t a7 = m68k_get_reg(NULL, M68K_REG_A7);
                uint32_t d0 = m68k_get_reg(NULL, M68K_REG_D0);
                uint32_t d1 = m68k_get_reg(NULL, M68K_REG_D1);
                uint32_t a0 = m68k_get_reg(NULL, M68K_REG_A0);
                uint32_t a1 = m68k_get_reg(NULL, M68K_REG_A1);
                printf("INJECT regs pc=%08" PRIx32 " sr=%08" PRIx32
                       " a5=%08" PRIx32 " a7=%08" PRIx32 "\n"
                       "INJECT regs d0=%08" PRIx32 " d1=%08" PRIx32
                       " a0=%08" PRIx32 " a1=%08" PRIx32 "\n",
                       pc, sr, a5, a7, d0, d1, a0, a1);
                return;
        }

        if (!strcmp(cmd, "mem")) {
                char *saddr = strtok_r(NULL, " \t", &save);
                char *slen  = strtok_r(NULL, " \t", &save);
                unsigned long addr, len;
                char *end = NULL;
                if (!saddr || !slen) {
                        printf("INJECT ERR mem needs addr len (hex)\n");
                        return;
                }
                addr = strtoul(saddr, &end, 16);
                if (*saddr == 0 || (end && *end)) {
                        printf("INJECT ERR bad addr '%s'\n", saddr);
                        return;
                }
                len = strtoul(slen, &end, 16);
                if (*slen == 0 || (end && *end) || len > 1024) {
                        printf("INJECT ERR bad len '%s' (max 0x400)\n", slen);
                        return;
                }
                uint8_t *ram = ram_get_base();
                /* Only expose the emulated RAM window. */
                if (addr >= (4u * 1024u * 1024u) ||
                    addr + len > (4u * 1024u * 1024u)) {
                        printf("INJECT ERR mem addr out of RAM\n");
                        return;
                }
                printf("INJECT mem %08lx %lx", addr, len);
                for (unsigned long i = 0; i < len; i++) {
                        if ((i & 0x1f) == 0) printf("\nINJECT ");
                        printf("%02x", ram[addr + i]);
                }
                printf("\nINJECT mem done\n");
                return;
        }

        if (!strcmp(cmd, "guest_pause")) {
                /* Stop scheduling new 68k instructions. Audio + video
                 * DMA keep running on their own; VBL no longer advances
                 * the guest. Use before an fb dump for an atomic shot. */
                extern volatile bool guest_paused;
                guest_paused = true;
                printf("INJECT guest_pause on\n");
                return;
        }

        if (!strcmp(cmd, "guest_resume")) {
                extern volatile bool guest_paused;
                guest_paused = false;
                printf("INJECT guest_resume\n");
                return;
        }

        if (!strcmp(cmd, "fb")) {
                /* Dump the emulated framebuffer as a single base-hex line
                 * per 100-byte row. 800x600x1bpp = 60000 bytes. Start
                 * address is the patched Mac Plus screen base (0x3F1220). */
                uint8_t *ram = ram_get_base();
                const uint32_t base = 0x003F1220u;
                const uint32_t rowbytes = 100u;
                const uint32_t rows = 600u;
                printf("INJECT fb begin 800x600 %" PRIu32 " %" PRIu32 "\n",
                       rowbytes, rows);
                for (uint32_t y = 0; y < rows; y++) {
                        printf("INJECT fb %03" PRIu32 " ", y);
                        for (uint32_t x = 0; x < rowbytes; x++) {
                                printf("%02x", ram[base + y*rowbytes + x]);
                        }
                        printf("\n");
                }
                printf("INJECT fb end\n");
                return;
        }

        if (!strcmp(cmd, "test_tone")) {
                char *v = strtok_r(NULL, " \t", &save);
                bool on = v && (!strcmp(v, "on") || !strcmp(v, "1"));
                audio_debug_set_test_tone(on);
                printf("INJECT test_tone %s\n", on ? "on" : "off");
                return;
        }

        if (!strcmp(cmd, "audio_stats")) {
                printf("INJECT audio_stats underruns=%" PRIu32
                       " dropped=%" PRIu32 " ring=%" PRIu32
                       " irq=%" PRIu32 " mclk=%" PRIu32
                       " i2s_target_mHz=%" PRIu32
                       " i2s_actual_mHz=%" PRIu32
                       " i2s_div_fixed8=%" PRIu32 "\n",
                       audio_debug_underruns_get(),
                       audio_debug_dropped_get(),
                       audio_debug_ring_level_get(),
                       audio_debug_irq_count_get(),
                       audio_debug_mclk_hz_get(),
                       audio_debug_i2s_target_millihz_get(),
                       audio_debug_i2s_actual_millihz_get(),
                       audio_debug_i2s_clkdiv_fixed8_get());
                return;
        }

        if (!strcmp(cmd, "clock")) {
                /* Report emulated-time vs wall-time so the host can
                 * compute exact emulator speed ratio. Emulated time is
                 * umac's global_time_us (advanced by the m68k loop).
                 * Wall time is to_us_since_boot(now). Ratio = emulated/wall;
                 * 1.0 = perfect real-time, <1.0 = running slow (V_TICK lags),
                 * >1.0 = running fast. */
                absolute_time_t now = get_absolute_time();
                printf("INJECT clock emulated_us=%llu wall_us=%llu\n",
                       (unsigned long long)umac_get_global_time_us(),
                       (unsigned long long)to_us_since_boot(now));
                return;
        }

        if (!strcmp(cmd, "curap")) {
                /* Dump CurApName ($910) — pstring naming the current
                 * foreground process. Useful after-click sanity check. */
                uint8_t *ram = ram_get_base();
                uint8_t n = ram[0x910];
                if (n > 31) n = 31;
                printf("INJECT curap len=%u \"", n);
                for (int i = 0; i < n; i++) {
                        uint8_t c = ram[0x911 + i];
                        if (c >= 0x20 && c < 0x7f)
                                putchar(c);
                        else
                                printf("\\x%02x", c);
                }
                printf("\"\n");
                return;
        }

        printf("INJECT ERR unknown command '%s'\n", cmd);
}

static void uart_inject_poll(void)
{
        while (true) {
                int ch = getchar_timeout_us(0);

                if (ch == PICO_ERROR_TIMEOUT)
                        break;
                if (ch == '\r' || ch == '\n') {
                        if (!uart_inject_len)
                                continue;
                        uart_inject_line[uart_inject_len] = 0;
                        uart_inject_handle_line(uart_inject_line);
                        uart_inject_len = 0;
                        continue;
                }
                if ((unsigned char)ch < 0x20 || (unsigned char)ch > 0x7e)
                        continue;
                if (uart_inject_len + 1 < sizeof(uart_inject_line)) {
                        uart_inject_line[uart_inject_len++] = (char)ch;
                } else {
                        uart_inject_len = 0;
                        printf("INJECT ERR line too long\n");
                }
        }
}

/* Notebook: 1 = be a USB device on port A (serial console, the microSD card as a drive) until this goes back to 0.
 * Set over the debug port, or by anything on the Mac side later. Host is the default and stays so with a charger or
 * a computer on the port: the keyboard's USB and ports B/C sit behind the hub on the host path. While it is a device the keys come over I2C (src/kbd_i2c.c). */
volatile uint32_t usb_device_request;
volatile uint32_t usb_role_now;         /* for the debugger: 0 none, 1 device, 2 host */

static bool usb_host_requested(void)
{
#if defined(VINTAGE_NOTEBOOK_RP2350B)
        return !usb_device_request;
#else
        /* USB_ID is grounded by an OTG host adapter/cable. */
        return !gpio_get(GPIO_USB_ID);
#endif
}

#if defined(VINTAGE_NOTEBOOK_RP2350B)
/* USB_HOST_EN (GPIO3) switches the USB muxes to the hub, enables the TPS61023 5 V boost and the port switches.
 * The port switches U68 / U69 see USB_HOST_EN through 100 k / 1 uF (R82/C83, R83/C84): on 13-60 ms after the boost, but
 * EN needs ~210 ms (100 ms x ln(3.3 / 0.4)) to fall below VIL 0.4 V after USB_HOST_EN goes low.  Re-enabling sooner
 * would start the boost with the port switches still on (no stagger), so keep the path off at least 300 ms. */
#define USB_HOST_PATH_MIN_OFF_MS 300
static void usb_host_path_set(bool on)
{
        static bool path_on = false;
        static absolute_time_t off_at = 0;

        if (on && !path_on && off_at != 0) {
                int64_t off_ms = absolute_time_diff_us(off_at, get_absolute_time()) / 1000;
                if (off_ms < USB_HOST_PATH_MIN_OFF_MS)
                        sleep_ms((uint32_t)(USB_HOST_PATH_MIN_OFF_MS - off_ms));
        }
        if (!on && path_on)
                off_at = get_absolute_time();
        path_on = on;
        gpio_put(GPIO_USB_HOST_EN, on);
}
#define USB_VBUS_LOG_VALUE      (-1)            /* no VBUS sense pin on the notebook (GPIO46 is the switch sense) */
#else
static inline void usb_host_path_set(bool on) { (void)on; }
#define USB_VBUS_LOG_VALUE      ((int)gpio_get(GPIO_VBUS_VSENSE))
#endif

static usb_role_t usb_requested_role(void)
{
        if (force_usb_host && !usb_device_request)     /* host unless device mode was asked for (notebook) */
                return USB_ROLE_HOST;

#if PICO_UMAC_USE_USB_CDC_CONSOLE
        return usb_host_requested() ? USB_ROLE_HOST : USB_ROLE_DEVICE;
#else
        return usb_host_requested() ? USB_ROLE_HOST : USB_ROLE_NONE;
#endif
}

static void usb_role_init(void)
{
        gpio_init(GPIO_USB_ID);
        gpio_set_dir(GPIO_USB_ID, GPIO_IN);
        gpio_pull_up(GPIO_USB_ID);
#if defined(VINTAGE_NOTEBOOK_RP2350B)
        gpio_init(GPIO_USB_HOST_EN);
        gpio_set_dir(GPIO_USB_HOST_EN, GPIO_OUT);
        gpio_put(GPIO_USB_HOST_EN, 0);          /* boot = device path, as the 100 k pull-down holds it */
#endif
}

static void usb_stop_role(void)
{
        switch (usb_role) {
        case USB_ROLE_HOST:
                printf("USB host disable\n");
                tuh_deinit(0);
                usb_host_path_set(false);
                hid_usb_host_gone();            /* no unmount comes for the keyboard: let the I2C side take over */
                break;
#if PICO_UMAC_USE_USB_CDC_CONSOLE
        case USB_ROLE_DEVICE:
                printf("USB CDC device disable\n");
                usb_cdc_stdio_set_active(false);
#if USE_SD_DISKS && PICO_UMAC_USB_DEVICE_SD
                sd_export_flush();
#endif
                tud_disconnect();
                tud_deinit(0);
#if USE_SD_DISKS && PICO_UMAC_USB_DEVICE_SD
                sd_disks_export_request = 0;    /* the Mac's core mounts the card again */
#endif
                break;
#endif
        case USB_ROLE_NONE:
        default:
                break;
        }

        usb_role = USB_ROLE_NONE;
        usb_role_now = (uint32_t)usb_role;
}

static void usb_start_role(usb_role_t role)
{
        tusb_rhport_init_t init = {
                .speed = TUSB_SPEED_AUTO,
        };

        switch (role) {
#if PICO_UMAC_USE_USB_CDC_CONSOLE
        case USB_ROLE_DEVICE:
                init.role = TUSB_ROLE_DEVICE;
                printf("USB CDC device enable (USB_ID high)\n");
#if USE_SD_DISKS && PICO_UMAC_USB_DEVICE_SD
                /* The Mac's core lets go of the card first (its poll runs every 0.1 s). */
                sd_disks_export_request = 1;
                for (int i = 0; i < 300 && !sd_disks_exported(); i++)
                        sleep_ms(10);
#endif
                if (tusb_init(0, &init)) {
                        usb_cdc_stdio_set_active(true);
                        usb_role = USB_ROLE_DEVICE;
                        usb_role_now = (uint32_t)usb_role;
                } else {
                        usb_cdc_stdio_set_active(false);
                        printf("USB CDC device init failed\n");
                }
                break;
#endif
        case USB_ROLE_HOST:
                init.role = TUSB_ROLE_HOST;
                printf("USB host enable (USB_ID=%d, VBUS=%d)\n", gpio_get(GPIO_USB_ID) ? 1 : 0, USB_VBUS_LOG_VALUE);
                usb_host_path_set(true);
                if (tusb_init(0, &init)) {
                        usb_role = USB_ROLE_HOST;
                        usb_role_now = (uint32_t)usb_role;
                } else {
                        printf("USB host init failed\n");
                }
                break;
        case USB_ROLE_NONE:
        default:
                break;
        }
}

static void usb_task(void)
{
        static bool sampled = false;
        static bool last_request = false;
        static absolute_time_t last_change = 0;
        absolute_time_t now = get_absolute_time();
        bool request = usb_host_requested();

        if (!sampled) {
                sampled = true;
                last_request = request;
                last_change = now;
                usb_start_role(usb_requested_role());
        }

        if (request != last_request) {
                last_request = request;
                last_change = now;
        }

        if (absolute_time_diff_us(last_change, now) >= 20 * 1000) {
                usb_role_t desired = usb_requested_role();
                if (desired != usb_role) {
                        printf("USB role change %d -> %d (USB_ID=%d)\n",
                               (int)usb_role, (int)desired, usb_host_requested() ? 0 : 1);
                        usb_stop_role();
                        sleep_ms(150);
                        usb_start_role(desired);
                        sleep_ms(150);
                }
        }

        if (usb_role == USB_ROLE_HOST) {
                if (usb_attach_events != usb_attach_events_logged) {
                        usb_attach_events_logged = usb_attach_events;
                }
                if (usb_remove_events != usb_remove_events_logged) {
                        usb_remove_events_logged = usb_remove_events;
                }
                tuh_task();
                hid_app_task();
#if defined(VINTAGE_NOTEBOOK_RP2350B)
                kbd_dfu_task();
#endif
#if USE_USB_MSC_STORAGE
                usb_msc_storage_task();
#endif
#if PICO_UMAC_USE_USB_CDC_CONSOLE
        } else if (usb_role == USB_ROLE_DEVICE) {
                usb_cdc_stdio_task();
#if USE_SD_DISKS && PICO_UMAC_USB_DEVICE_SD
                sd_export_idle();
#endif
#endif
        }
}

static void     io_init()
{
#ifdef GPIO_LED_PIN
        gpio_init(GPIO_LED_PIN);
        gpio_set_dir(GPIO_LED_PIN, GPIO_OUT);
#endif
#if defined(VINTAGE_NOTEBOOK_RP2350B)
        /* Debug UART RX (J14 pin 7) floats when no probe is plugged in: the reset pull-down makes it a
         * permanent BREAK, and on RP2350 A2 (erratum E9) an undriven input with IE on sits near 2.2 V. */
        gpio_pull_up(PICO_DEFAULT_UART_RX_PIN);
#endif

#if defined(VINTAGE_NOTEBOOK_RP2350B)
        /* Notebook peripherals that have no driver yet: park them in their safe state. */
        gpio_init(GPIO_ESP_EN);                 /* ESP32-C3 held off (no external pull: drive it, never leave it an input) */
        gpio_set_dir(GPIO_ESP_EN, GPIO_OUT);
        gpio_put(GPIO_ESP_EN, 0);
        static const uint notebook_inputs_pullup[] = { GPIO_SD_CD_N, GPIO_TP_CLICK_N };
        static const uint notebook_inputs[] = { GPIO_PWR_INT_N, GPIO_LID_N, GPIO_TP_INT };
        for (uint i = 0; i < sizeof(notebook_inputs_pullup) / sizeof(notebook_inputs_pullup[0]); i++) {
                gpio_init(notebook_inputs_pullup[i]);
                gpio_set_dir(notebook_inputs_pullup[i], GPIO_IN);
                gpio_pull_up(notebook_inputs_pullup[i]);
        }
        for (uint i = 0; i < sizeof(notebook_inputs) / sizeof(notebook_inputs[0]); i++) {
                gpio_init(notebook_inputs[i]);
                gpio_set_dir(notebook_inputs[i], GPIO_IN);
                gpio_disable_pulls(notebook_inputs[i]);  /* external pull-ups on PWR_INT_N, LID_N, TP RDY */
        }
        /* microSD: the board has no pull-ups on CMD / DAT0-DAT2 (docs/pinmap.md). The card
         * needs them pulled high, DAT1 / DAT2 even in SPI mode where they are unused; the reset pull-downs would
         * hold them low. Pulls only: the SD driver sets the pin functions later and the pulls stay. */
        static const uint notebook_sd_pullup[] = { GPIO_SD_CMD, GPIO_SD_D0, GPIO_SD_D1, GPIO_SD_D2 };
        for (uint i = 0; i < sizeof(notebook_sd_pullup) / sizeof(notebook_sd_pullup[0]); i++)
                gpio_pull_up(notebook_sd_pullup[i]);
        /* USB_ID_N (GPIO1) is an open-drain line with R256 (2.2 k) to +3V3. A level pulled down by the pad at reset turns Q55 on
         * and switches the port A sink path off; the pull-up here ends that as early as firmware can. */
        gpio_pull_up(GPIO_USB_ID);
        /* Analogue inputs: GPIO46 switch sense (VSYS/2), GPIO40 / GPIO47 cell voltages x 0.680.
         * No digital input, no pulls. */
        static const uint notebook_adc[] = { GPIO_PWR_SW_SENSE, GPIO_VCELL_L, GPIO_VCELL_R };
        for (uint i = 0; i < sizeof(notebook_adc) / sizeof(notebook_adc[0]); i++) {
                /* as hardware_adc adc_gpio_init(): function NULL (output driver off), no pulls, IE off */
                gpio_set_function(notebook_adc[i], GPIO_FUNC_NULL);
                gpio_disable_pulls(notebook_adc[i]);
                gpio_set_input_enabled(notebook_adc[i], false);
        }
#else
        gpio_init(GPIO_VBUS_VSENSE);
        gpio_set_dir(GPIO_VBUS_VSENSE, GPIO_IN);
#endif

        usb_role_init();
}

static void log_reset_cause(void)
{
        uint32_t cause = powman_hw->chip_reset;
        uint32_t boot_count = powman_hw->scratch[0] + 1u;

        powman_hw->scratch[0] = boot_count;
        printf("Boot count=%u reset_cause=0x%08x", (unsigned int)boot_count, (unsigned int)cause);
/* Pico SDK 2.2.0 calls this bit ..._RSM_BITS, 2.3.0 ..._PSM_BITS (same bit 28). */
#if defined(POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_RSM_BITS)
        if (cause & POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_RSM_BITS)
#else
        if (cause & POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_PSM_BITS)
#endif
                printf(" watchdog_rsm");
        if (cause & POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_SWCORE_BITS)
                printf(" watchdog_swcore");
        if (cause & POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_POWMAN_BITS)
                printf(" watchdog_powman");
        if (cause & POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_POWMAN_ASYNC_BITS)
                printf(" watchdog_powman_async");
        if (cause & POWMAN_CHIP_RESET_HAD_HZD_SYS_RESET_REQ_BITS)
                printf(" hzd_sysreset");
        if (cause & POWMAN_CHIP_RESET_HAD_DP_RESET_REQ_BITS)
                printf(" dp_reset");
        if (cause & POWMAN_CHIP_RESET_HAD_RUN_LOW_BITS)
                printf(" run_low");
        if (cause & POWMAN_CHIP_RESET_HAD_BOR_BITS)
                printf(" bor");
        if (cause & POWMAN_CHIP_RESET_HAD_POR_BITS)
                printf(" por");
        if (cause & POWMAN_CHIP_RESET_HAD_GLITCH_DETECT_BITS)
                printf(" glitch");
        if (cause & POWMAN_CHIP_RESET_HAD_SWCORE_PD_BITS)
                printf(" swcore_pd");
        if (cause & POWMAN_CHIP_RESET_HAD_RESCUE_BITS)
                printf(" rescue");
        if (cause & POWMAN_CHIP_RESET_DOUBLE_TAP_BITS)
                printf(" double_tap");
        printf("\n");
}

void tuh_mount_cb(uint8_t dev_addr)
{
#if defined(VINTAGE_NOTEBOOK_RP2350B)
        kbd_dfu_mount(dev_addr);        /* the keyboard in its bootloader: load its firmware (src/kbd_dfu.c) */
#endif
        (void)dev_addr;
}

void tuh_umount_cb(uint8_t dev_addr)
{
#if defined(VINTAGE_NOTEBOOK_RP2350B)
        kbd_dfu_umount(dev_addr);
#endif
        (void)dev_addr;
}

void tuh_event_hook_cb(uint8_t rhport, uint32_t eventid, bool in_isr)
{
        (void)rhport;
        (void)in_isr;

        if (eventid == HCD_EVENT_DEVICE_ATTACH || eventid == HCD_EVENT_DEVICE_REMOVE) {
                if (eventid == HCD_EVENT_DEVICE_ATTACH)
                        usb_attach_events++;
                else
                        usb_remove_events++;
        }
}

#if defined(VINTAGE_NOTEBOOK_RP2350B)
/* The Mac's clock and the RTC chip. Start-up: main() gives the Mac the chip's time. Here (core 0, with the other I2C0
 * users): when the Mac has written its clock register, i.e. somebody set the date or time on the Mac, the chip is set
 * to it one second after the last byte. Only a time the chip can hold and the Mac can count (2024..2039). */
volatile struct rtc_sync_status {
        uint32_t from_chip;             /* the Mac got its time from the chip at start-up */
        uint32_t boot_seconds;          /* the Mac's clock at start-up, seconds since 1904 */
        uint32_t chip_sets, chip_set_fails;     /* times the Mac's clock went to the chip */
        uint32_t last_set_seconds;
} rtc_sync_status;

static void rtc_sync_poll(void)
{
        static uint32_t seen, settle_us;
        static bool pending;
        uint32_t w = umac_rtc_guest_writes;

        if (w != seen) {
                seen = w;
                pending = true;
                settle_us = time_us_32() + 1000000u;
        }
        if (pending && (int32_t)(time_us_32() - settle_us) >= 0) {
                struct rv3028_time t;
                uint32_t s = umac_rtc_get_seconds();

                pending = false;
                rv3028_from_mac_seconds(s, &t);
                if (t.year < 2024 || t.year > 2039)
                        return;
                if (rv3028_set_time(&t)) {
                        rtc_sync_status.chip_sets++;
                        rtc_sync_status.last_set_seconds = s;
                } else {
                        rtc_sync_status.chip_set_fails++;
                }
        }
}
#endif

static void     poll_led_etc()
{
#if defined(VINTAGE_NOTEBOOK_RP2350B)
        power_monitor_poll();                   /* switch-off -> panel standby; cell voltages */
#ifdef UMAC_PB100
        {
                /* The Mac asks its power manager for the battery (umac pb100.c): give it the fuller cell, on the scale its
                 * gauge was made for (a lead-acid battery, volts = 5.12 + byte / 100). Measured on the Pi test machine with
                 * System 7.1's Battery desk accessory, 2026-12-22: 8 bars from byte 120, 7 at 115, 6 at 105-110, 5 at 100,
                 * 4 at 95, 3 at 85-90, 2 at 80; the system's low-battery warnings start below 73. 3.40 V of a lithium cell
                 * is put at 73 and 4.10 V at 120, in a straight line. There is no charger sense on the board: the switch
                 * node standing above any cell (USB gives about 4.7 V there) is taken as "charger in".
                 * With the charger in the Mac reads the same byte on a higher scale (a lead-acid battery on charge stands
                 * higher), and a full cell showed as half. Measured the
                 * same way with the charger flag: 3 bars at 100, 4 at 120, 5 at 135, 6 at 150, 7 at 165, 8 at 176 and 190,
                 * SuperClock's mark full from 176. So with the charger: 3.40 V at 75, 4.10 V at 180. */
                uint32_t l = power_monitor_cell_shown(0) * 10u, r = power_monitor_cell_shown(1) * 10u, mv = l > r ? l : r;
                bool usb = power_monitor_switch_node_mv() > 4350u;
                int byte = !mv ? 176 : usb ? 75 + ((int)mv - 3400) * 105 / 700 : 73 + ((int)mv - 3400) * 47 / 700;

                pb100_battery.volts_byte = (uint8_t)(byte < 40 ? 40 : byte > 200 ? 200 : byte);
                pb100_battery.charger = usb || !mv;
        }
#endif
        if (debug_core1_stage >= 5) {           /* core 1 has finished with I2C0 (audio_init) */
                trackpad_poll();
                kbd_i2c_poll();                 /* the keyboard's keys over I2C while no USB keyboard is there */
                rtc_sync_poll();
        }
#endif
        static absolute_time_t last = 0;
        static absolute_time_t host_window = 0;
        static uint8_t host_phase = 0;
        static bool led_on = false;
        static uint8_t last_audio_stage = 0xffu;
        static absolute_time_t last_via_timer_log = 0;
        static uint32_t last_via_timer_writes;
        static uint32_t last_via_timer_reads;
        absolute_time_t now = get_absolute_time();
        uint8_t audio_stage = audio_debug_stage_get();
        uint32_t via_timer_writes = via_debug_timer_write_count();
        uint32_t via_timer_reads = via_debug_timer_read_count();

        if (runtime_diag && audio_stage != last_audio_stage) {
                last_audio_stage = audio_stage;
                printf("Audio stage=%u\n", (unsigned int)audio_stage);
        }

        if (runtime_diag &&
            (via_timer_writes != last_via_timer_writes ||
             via_timer_reads != last_via_timer_reads)) {
                if (absolute_time_diff_us(last_via_timer_log, now) >= 1000 * 1000) {
                        last_via_timer_log = now;
                        last_via_timer_writes = via_timer_writes;
                        last_via_timer_reads = via_timer_reads;
                        printf("VIA timer accesses: writes=%" PRIu32 " reads=%" PRIu32 "\n",
                               via_timer_writes, via_timer_reads);
                }
        }

        if (usb_role == USB_ROLE_HOST) {
                if (hid_report_count != last_hid_report_count) {
                        last_hid_report_count = hid_report_count;
                        host_window = now;
                }

                if (hid_mount_count) {
                        led_on = absolute_time_diff_us(host_window, now) >= 120 * 1000;
                } else if (absolute_time_diff_us(last, now) > 120 * 1000) {
                        last = now;
                        host_phase = (uint8_t)((host_phase + 1u) & 7u);
                        led_on = (host_phase == 0u) || (host_phase == 2u);
                }
        } else if (absolute_time_diff_us(last, now) > 500 * 1000) {
                last = now;
                host_phase = 0;
                led_on = !led_on;
        }

#ifdef GPIO_LED_PIN
        gpio_put(GPIO_LED_PIN, led_on);
#else
        (void)led_on;
#endif
}

static int umac_cursor_button = 0;
static const bool auto_audio_probe = false;

static void guest_audio_probe_task(absolute_time_t now)
{
        static absolute_time_t started_at;
        static int probe_stage = 0;
        /* Strategy: Cmd-A to Select-All in Finder, Cmd-O to open the
         * selected items. This should at least open every folder/app
         * in the active Finder window. If the audio test app is in
         * there, it will launch and start writing to SoundBase.
         */
        static const int64_t probe_step_delays_ms[] = {
                12000, 12040, 12080, 12120, /* Cmd-A */
                12500, 12540, 12580, 12620, /* Cmd-O */
                20000, 20040, 20080, 20120, /* Cmd-A again */
                20500, 20540, 20580, 20620, /* Cmd-O again */
        };

        if (!auto_audio_probe)
                return;

        if (!to_us_since_boot(started_at))
                started_at = now;

        if (probe_stage >= (int)count_of(probe_step_delays_ms))
                return;

        absolute_time_t step_deadline = delayed_by_ms(started_at, probe_step_delays_ms[probe_stage]);

        if (absolute_time_diff_us(step_deadline, now) < 0)
                return;

        switch (probe_stage) {
        case 0:
                printf("Audio probe: Cmd-A round 1\n");
                umac_kbd_event(MKC_Command, 1);
                break;
        case 1:
                umac_kbd_event(MKC_A, 1);
                break;
        case 2:
                umac_kbd_event(MKC_A, 0);
                break;
        case 3:
                umac_kbd_event(MKC_Command, 0);
                break;
        case 4:
                printf("Audio probe: Cmd-O round 1\n");
                umac_kbd_event(MKC_Command, 1);
                break;
        case 5:
                umac_kbd_event(MKC_O, 1);
                break;
        case 6:
                umac_kbd_event(MKC_O, 0);
                break;
        case 7:
                umac_kbd_event(MKC_Command, 0);
                break;
        case 8:
                printf("Audio probe: Cmd-A round 2\n");
                umac_kbd_event(MKC_Command, 1);
                break;
        case 9:
                umac_kbd_event(MKC_A, 1);
                break;
        case 10:
                umac_kbd_event(MKC_A, 0);
                break;
        case 11:
                umac_kbd_event(MKC_Command, 0);
                break;
        case 12:
                printf("Audio probe: Cmd-O round 2\n");
                umac_kbd_event(MKC_Command, 1);
                break;
        case 13:
                umac_kbd_event(MKC_O, 1);
                break;
        case 14:
                umac_kbd_event(MKC_O, 0);
                break;
        case 15:
                umac_kbd_event(MKC_Command, 0);
                break;
        default:
                return;
        }

        probe_stage++;
}

#if USE_USB_MSC_STORAGE
static void poll_usb_removable_discs(void);
static int usb_disc_do_read(void *ctx, uint8_t *data, unsigned int offset, unsigned int len);
static int usb_disc_do_write(void *ctx, uint8_t *data, unsigned int offset, unsigned int len);
#endif

volatile bool guest_paused = false;

/* Cross-core signalling for the Core 0 worker that now owns the LCD
 * frame push. Core 1's poll_umac() used to call video_vsync() inline;
 * that's now handled by the main() loop on Core 0 to free Core 1 for
 * pure 68k emulation. Core 1 accumulates vsync counts from its VBL
 * catch-up; Core 0 drains the counter and calls video_vsync with
 * the accumulated vsyncs. uint32 reads/writes are atomic on M33 so
 * no lock needed for the single-writer / single-reader pattern.
 *
 * audio_task() is called unconditionally every Core 0 loop iteration
 * (it internally fast-paths when there's nothing to push); its DMA
 * kick-start line must run much more often than the guest's 60 Hz
 * frame production to keep the I2S DMA engine from stalling. */
volatile uint32_t shared_pending_lcd_vsyncs = 0;

/* --- Overrun PC forensics ------------------------------------------
 * When poll_umac()'s VBL catch-up loop fires more than once per call,
 * Musashi fell behind by at least one wall-clock VBL. We snapshot the
 * 68K PC at that moment and the last 8 PCs sampled by the instruction
 * hook (at 1-in-256 rate) into a ring of overrun records. The UART
 * bridge can dump the ring to see where the guest was executing when
 * the stall happened — helps distinguish "bare decode" from OS traps
 * from ROM housekeeping. */

#define GUEST_SPEED_MAX_X16     (40 * 16)

volatile uint32_t vsync_dropped;        /* 60 Hz ticks not given to the Mac because it was more than 0.2 s behind */

#if defined(VINTAGE_NOTEBOOK_RP2350B) && defined(UMAC_PB100)
/* for the debugger: lid_debug_force 0 = the switch decides, 1 = shut, 2 = open; lid_debug_state = lid as taken (bit 0) |
 * power state << 8, written at each change */
volatile uint32_t lid_debug_force, lid_debug_state;
#endif

static void     poll_umac()
{
        static uint32_t vsync_backlog, vsync_backlog_period_us = MAC_VTICK_US_BASE;
        static absolute_time_t last_1hz = 0;
        static absolute_time_t last_vsync = 0;
        static uint32_t vsync_us_remainder = 0;
        static bool was_guest_paused = false;
        static uint64_t realtime_wall_start_us;
        static uint64_t realtime_guest_start_us;
        const uint64_t realtime_lead_us = 1000u;
        const uint64_t realtime_max_sleep_us = 5000u;
        uint32_t mac_vsyncs = 0;
        absolute_time_t now = get_absolute_time();
        uint64_t wall_now_us = to_us_since_boot(now);

        if (guest_paused) {
                was_guest_paused = true;
                realtime_wall_start_us = 0;
                return;
        }
#ifdef UMAC_PB100
        {
                /* Sleep and Shut Down (the Mac's own, through its power manager): the keyboard light goes out and comes back
                 * with the key that wakes the Mac. The panel goes black in video_ls060.c. A level never set since power-on is
                 * the keyboard's own full light. */
                static int was_down, light_before;
                int down;
#if defined(VINTAGE_NOTEBOOK_RP2350B)
                {
                        /* The lid's Hall switch (LID_N, low = shut). Half a second of the same level counts.
                         * lid_debug_force is for the debugger: 0 the switch, 1 shut, 2 open. */
                        static absolute_time_t lid_since;
                        static int lid_raw = -1, lid_now;
                        int raw = lid_debug_force ? lid_debug_force == 1 : !gpio_get(GPIO_LID_N);

                        if (raw != lid_raw) {
                                lid_raw = raw;
                                lid_since = now;
                        } else if (raw != lid_now && absolute_time_diff_us(lid_since, now) >= 500000) {
                                lid_now = raw;
                                pb100_lid(raw);
                                lid_debug_state = (uint32_t)raw | (uint32_t)pb100_power_state() << 8;
                        }
                }
#endif
                down = pb100_power_state();

                if (down && !was_down) {
                        light_before = hid_kbd_backlight_get();
                        hid_kbd_backlight_set(0);
                } else if (!down && was_down)
                        hid_kbd_backlight_set(light_before < 0 ? 8 : light_before);
                was_down = down;
        }
#endif
        if (was_guest_paused) {
                now = get_absolute_time();
                wall_now_us = to_us_since_boot(now);
                last_1hz = now;
                last_vsync = now;
                vsync_us_remainder = 0;
                realtime_wall_start_us = wall_now_us;
                realtime_guest_start_us = umac_get_global_time_us();
                was_guest_paused = false;
        }
        if (!realtime_wall_start_us) {
                realtime_wall_start_us = wall_now_us;
                realtime_guest_start_us = umac_get_global_time_us();
        } else {
                uint64_t wall_elapsed_us = wall_now_us - realtime_wall_start_us;
                uint64_t guest_elapsed_us = umac_get_global_time_us() - realtime_guest_start_us;

#if defined(VINTAGE_NOTEBOOK_RP2350B)
                /* Spare time makes the Mac faster instead of being slept away; timers and the 60 Hz tick stay real. */
                if (guest_elapsed_us > wall_elapsed_us + realtime_lead_us) {
                        if (umac_speed_x16 < GUEST_SPEED_MAX_X16)
                                umac_speed_x16++;
                } else if (wall_elapsed_us > guest_elapsed_us + 5000u) {
                        umac_speed_x16 = umac_speed_x16 > 8 * 16 + 2 ? umac_speed_x16 - 2 : 8 * 16;
                        if (wall_elapsed_us > guest_elapsed_us + 250000u)       /* far behind: do not race to catch up */
                                realtime_guest_start_us -= wall_elapsed_us - guest_elapsed_us;
                }
#endif
                if (guest_elapsed_us > wall_elapsed_us + realtime_lead_us) {
                        uint64_t sleep_for_us = guest_elapsed_us - wall_elapsed_us - realtime_lead_us;

                        if (sleep_for_us > realtime_max_sleep_us)
                                sleep_for_us = realtime_max_sleep_us;
#if defined(VINTAGE_NOTEBOOK_RP2350B)
                        /* Ahead of real time: run more Mac instructions until real time has caught up, instead of
                         * sleeping (2026-12-21). The speed figure above follows the load slowly (1/16 MHz a pass), so
                         * a program whose ticks are heavy and light in turn kept the figure of its heavy ticks and
                         * slept through the light ones: 22 % of this core asleep while Bad Apple at 512x384 was
                         * missing ticks. The Mac's clock does not move during these. */
#ifdef UMAC_PB100
                        if (pb100_power_state())        /* the Mac is asleep or shut down: this core rests too */
                                sleep_us((uint32_t)sleep_for_us);
                        else
#endif
                        {
                                extern void umac_run_extra(uint32_t cycles);
                                uint64_t until = time_us_64() + sleep_for_us;
                                do
                                        umac_run_extra(4096);
                                while (time_us_64() < until);
                        }
#else
                        sleep_us((uint32_t)sleep_for_us);
#endif
                        now = get_absolute_time();
                }
        }
        umac_loop();
#if USE_USB_MSC_STORAGE
        poll_usb_removable_discs();
#endif
#if USE_SD_DISKS
        sd_disks_poll();                /* image files on the microSD card as the Mac's drives 1 and 2 */
#endif
        wifi_link_poll();               /* the Wi-Fi bars in the menu bar */

        /* Watch the guest-side overrun counter in the Bad Apple player.
         * A5 points to the app globals when the player is the active
         * context; following A5 → V_WORK_PTR → WORK_DIAG_OVERRUNS gives
         * us the player's own overrun count. Log V_TICK / V_FRAME_MOD
         * on each increment so we can see which video frame indices
         * the player is consistently dropping ticks at. */
        {
                ovr_dbg_polls++;
                uint32_t a5 = m68k_get_reg(NULL, M68K_REG_A5) & 0xFFFFFF;
                ovr_dbg_last_a5 = a5;
                if (a5 >= 0x100000u && a5 + 128u < RAM_SIZE) {
                        ovr_dbg_a5_ok++;
                        uint32_t wpo = a5 + V_WORK_PTR_OFF_FROM_A5;
                        uint32_t wp =
                                ((uint32_t)umac_ram[wpo] << 24) |
                                ((uint32_t)umac_ram[wpo + 1] << 16) |
                                ((uint32_t)umac_ram[wpo + 2] << 8)  |
                                ((uint32_t)umac_ram[wpo + 3]);
                        wp &= 0xFFFFFFu;
                        ovr_dbg_last_wp = wp;
                        /* V_WORK_PTR may live anywhere above the low-memory
                         * globals (~0x2000 safe floor) and below the end of
                         * RAM minus the diag counter offset. */
                        if (wp >= 0x2000u &&
                            wp + WORK_DIAG_OVERRUNS_OFF + 4u < RAM_SIZE) {
                                ovr_dbg_wp_ok++;
                                uint32_t co = wp + WORK_DIAG_OVERRUNS_OFF;
                                uint32_t cnt =
                                        ((uint32_t)umac_ram[co] << 24) |
                                        ((uint32_t)umac_ram[co + 1] << 16) |
                                        ((uint32_t)umac_ram[co + 2] << 8)  |
                                        ((uint32_t)umac_ram[co + 3]);
                                ovr_dbg_last_cnt = cnt;
                                if (ovr_prev_valid && cnt != ovr_prev_count) {
                                        uint32_t tco = a5 + V_TICK_OFF_FROM_A5;
                                        uint32_t fmo = a5 + V_FRAME_MOD_OFF_FROM_A5;
                                        uint16_t vt =
                                                ((uint16_t)umac_ram[tco] << 8) |
                                                (uint16_t)umac_ram[tco + 1];
                                        uint16_t fm =
                                                ((uint16_t)umac_ram[fmo] << 8) |
                                                (uint16_t)umac_ram[fmo + 1];
                                        uint32_t slot = ovr_idx & (OVR_RING_LEN - 1);
                                        struct ovr_record *rec =
                                                (struct ovr_record *)&ovr_ring[slot];
                                        rec->serial      = ovr_total;
                                        rec->pc          =
                                                m68k_get_reg(NULL, M68K_REG_PC)
                                                & 0xFFFFFF;
                                        rec->a5          = a5;
                                        rec->wp          = wp;
                                        rec->v_tick      = vt;
                                        rec->v_frame_mod = fm;
                                        ovr_idx++;
                                        ovr_total++;
                                }
                                ovr_prev_count = cnt;
                                ovr_prev_valid = 1;
                        }
                }
        }

        if (!to_us_since_boot(last_vsync)) {
                last_vsync = now;
        }
        int64_t p_1hz = absolute_time_diff_us(last_1hz, now);
        int64_t p_vsync = absolute_time_diff_us(last_vsync, now);
        while (true) {
                uint32_t mac_vsync_period_us = MAC_VTICK_US_BASE;

                if (vsync_us_remainder + MAC_VTICK_US_REM >= MAC_VTICK_HZ)
                        mac_vsync_period_us++;
                if (p_vsync < (int64_t)mac_vsync_period_us)
                        break;

                vsync_backlog++;                /* one more 60 Hz tick is due; given to the Mac below */
                vsync_backlog_period_us = mac_vsync_period_us;
                last_vsync = delayed_by_us(last_vsync, mac_vsync_period_us);
                p_vsync -= mac_vsync_period_us;
                vsync_us_remainder += MAC_VTICK_US_REM;
                if (vsync_us_remainder >= MAC_VTICK_HZ)
                        vsync_us_remainder -= MAC_VTICK_HZ;
        }
        /* One tick per pass. When this core was held up for more than a tick (a card read, a heavy
         * slice) the ticks that had come due were all raised in the same pass: the Mac saw one interrupt, lost the
         * others (59.3 - 59.6 ticks a second under Bad Apple at 512x384), and the sound path was handed the same
         * buffer two or three times while the Mac's own sound stood still. Now each due tick is raised in its own
         * pass, so the Mac runs in between and makes up the lost ones over the next few slices. More than 12 behind
         * (0.2 s) is not made up. */
        if (vsync_backlog > 12u) {
                vsync_dropped += vsync_backlog - 12u;
                vsync_backlog = 12u;
        }
        if (vsync_backlog) {
                vsync_backlog--;
                umac_vsync_event();
                audio_vsync(vsync_backlog_period_us);
                mac_vsyncs = 1;
        }
        if (mac_vsyncs) {
                shared_pending_lcd_vsyncs += mac_vsyncs;
                /* The boot pause is there for the ROM's memory test only: show the Mac as soon as that is over */
                extern volatile uint32_t video_pause_until_us;
                if (video_pause_until_us && umac_ram_test_done())
                        video_pause_until_us = 0;
        }

        while (p_1hz >= 1000000) {
                umac_1hz_event();
                umac_rtc_tick();
                last_1hz = delayed_by_us(last_1hz, 1000000);
                p_1hz -= 1000000;
        }

        int dx = 0;
        int dy = 0;
        int b = umac_cursor_button;
        hid_mouse_consume(&dx, &dy, &b);
        if (dx || dy || b != umac_cursor_button) {
                umac_cursor_button = b;
                umac_mouse(dx, -dy, b);
        }

        guest_audio_probe_task(now);

        if (!kbd_queue_empty()) {
                uint16_t k = kbd_queue_pop();
                umac_kbd_event(k & 0xff, !!(k & 0x8000));
        }
}

#if USE_PSRAM
/* PSRAM above the Mac's RAM holds the sectors the Mac writes; they last until the next restart. */
static void     embedded_disc_overlay_init(void)
{
#ifdef UMAC_PB100
        /* the PowerBook's screen memory comes first above the Mac's RAM (umac pb100.c): 32 KB, or 64 KB at 800x600 */
        const size_t above = RAM_SIZE + PB_VRAM_SIZE;
#else
        const size_t above = RAM_SIZE;
#endif
        uint8_t *mem = detected_psram_size > above ? umac_ram + above : NULL;
        disc_overlay_init(umac_disc, sizeof(umac_disc), mem, mem ? detected_psram_size - above : 0);
}
#endif

static int __attribute__((unused)) embedded_disc_read(void *ctx, uint8_t *data, unsigned int offset, unsigned int len)
{
        (void)ctx;
        if (offset + len > sizeof(umac_disc))
                return -1;
        memcpy(data, umac_disc + offset, len);
        return (int)len;
}

static int __attribute__((unused)) embedded_disc_write(void *ctx, uint8_t *data, unsigned int offset, unsigned int len)
{
        (void)ctx;
        (void)data;
        (void)offset;
        /* Silently discard — embedded image lives in read-only flash but
         * we pretend it's writable so Finder doesn't mark the volume as
         * hardware-locked. */
        return (int)len;
}

#if USE_SD
static int      disc_do_read(void *ctx, uint8_t *data, unsigned int offset, unsigned int len)
{
        FIL *fp = (FIL *)ctx;
        f_lseek(fp, offset);
        unsigned int did_read = 0;
        FRESULT fr = f_read(fp, data, len, &did_read);
        if (fr != FR_OK || len != did_read) {
                printf("disc: f_read returned %d, read %u (of %u)\n", fr, did_read, len);
                return -1;
        }
        return 0;
}

static int      disc_do_write(void *ctx, uint8_t *data, unsigned int offset, unsigned int len)
{
        FIL *fp = (FIL *)ctx;
        f_lseek(fp, offset);
        unsigned int did_write = 0;
        FRESULT fr = f_write(fp, data, len, &did_write);
        if (fr != FR_OK || len != did_write) {
                printf("disc: f_write returned %d, read %u (of %u)\n", fr, did_write, len);
                return -1;
        }
        return 0;
}

static FIL discfp;
#endif

#if USE_USB_MSC_STORAGE
#define USB_DISC_SLOT_NONE 0xffu

static bool usb_disc_inserted[DISC_NUM_DRIVES];
static uint8_t usb_disc_drive_slot[DISC_NUM_DRIVES];
static bool usb_disc_slot_ejected[USB_MSC_STORAGE_IMAGE_SLOTS];
static uint32_t usb_msc_media_generation_seen;
static bool usb_startup_media_ready;

static void usb_disc_configure_slot(disc_descr_t *disc, uint8_t image_slot, bool fixed_media,
                                    bool media_present, bool read_only, uint32_t size)
{
        memset(disc, 0, sizeof(*disc));
        disc->base = NULL;
        disc->read_only = media_present ? read_only : 1;
        disc->fixed_media = fixed_media ? 1 : 0;
        disc->media_present = media_present ? 1 : 0;
        disc->size = media_present ? size : 0;
        if (fixed_media || image_slot != 0) {
                disc->op_ctx = (void *)(uintptr_t)image_slot;
                disc->op_read = usb_disc_do_read;
                disc->op_write = usb_disc_do_write;
        }
}

static bool usb_disc_try_configure_boot_slot(disc_descr_t discs[DISC_NUM_DRIVES])
{
        if (!usb_msc_storage_mounted() || !usb_msc_storage_image_open(0))
                return false;

        usb_disc_configure_slot(&discs[0], 0, true, true,
                                usb_msc_storage_image_read_only(0),
                                usb_msc_storage_image_size(0));
        return true;
}

static bool usb_disc_wait_for_startup_media(uint32_t quiet_ms, uint32_t attach_ms)
{
        uint32_t attach_seen = usb_attach_events;
        uint32_t media_seen = usb_msc_storage_media_generation();
        absolute_time_t until = make_timeout_time_ms(quiet_ms);

        debug_disc_setup_stage = 0x10u;
        while (!time_reached(until)) {
                usb_task();
                poll_led_etc();
                if (usb_msc_storage_image_open(0)) {
                        debug_disc_setup_stage = 0x11u;
                        return true;
                }
                if (usb_msc_storage_media_generation() != media_seen) {
                        debug_disc_setup_stage = 0x12u;
                        return usb_msc_storage_mounted();
                }
                if (usb_attach_events != attach_seen) {
                        attach_seen = usb_attach_events;
                        until = make_timeout_time_ms(attach_ms);
                        debug_disc_setup_stage = 0x13u;
                }
                debug_disc_setup_stage = 0x14u;
                sleep_ms(10);
        }

        debug_disc_setup_stage = 0x15u;
        return usb_msc_storage_media_generation() != media_seen &&
               usb_msc_storage_mounted();
}

static void usb_disc_clear_slot_ejected(void)
{
        for (uint8_t image_slot = 1; image_slot < USB_MSC_STORAGE_IMAGE_SLOTS; image_slot++)
                usb_disc_slot_ejected[image_slot] = false;
}

static void usb_disc_reset_drive_state(void)
{
        for (int drive_index = 1; drive_index < DISC_NUM_DRIVES; drive_index++) {
                usb_disc_inserted[drive_index] = false;
                usb_disc_drive_slot[drive_index] = USB_DISC_SLOT_NONE;
        }
}

static void usb_disc_compose_layout(uint8_t drive_slots[DISC_NUM_DRIVES])
{
        int next_drive = 1;

        for (int drive_index = 0; drive_index < DISC_NUM_DRIVES; drive_index++)
                drive_slots[drive_index] = USB_DISC_SLOT_NONE;

        for (uint8_t image_slot = 1;
             image_slot < USB_MSC_STORAGE_IMAGE_SLOTS && next_drive < DISC_NUM_DRIVES;
             image_slot++) {
                if (!usb_msc_storage_image_open(image_slot))
                        continue;
                if (usb_disc_slot_ejected[image_slot])
                        continue;
                drive_slots[next_drive++] = image_slot;
        }
}

static void usb_disc_init_removable_slots(disc_descr_t discs[DISC_NUM_DRIVES])
{
        usb_disc_clear_slot_ejected();
        usb_disc_reset_drive_state();
        for (int drive_index = 1; drive_index < DISC_NUM_DRIVES; drive_index++) {
                usb_disc_configure_slot(&discs[drive_index], 0,
                                        false, false, true, 0);
        }
}

static void usb_disc_scan_initial_removable_slots(disc_descr_t discs[DISC_NUM_DRIVES])
{
        uint8_t drive_slots[DISC_NUM_DRIVES];

        usb_msc_media_generation_seen = usb_msc_storage_media_generation();
        if (!usb_msc_storage_mounted())
                return;

        usb_disc_compose_layout(drive_slots);
        for (int drive_index = 1; drive_index < DISC_NUM_DRIVES; drive_index++) {
                uint8_t image_slot = drive_slots[drive_index];

                if (image_slot != USB_DISC_SLOT_NONE) {
                        usb_disc_configure_slot(&discs[drive_index], image_slot,
                                                false, true,
                                                usb_msc_storage_image_read_only(image_slot),
                                                usb_msc_storage_image_size(image_slot));
                        usb_disc_inserted[drive_index] = true;
                        usb_disc_drive_slot[drive_index] = image_slot;
                }
        }
}

static void usb_disc_apply_runtime_slot(int drive_index, uint8_t image_slot, bool media_present,
                                        bool read_only, uint32_t size)
{
        disc_descr_t disc;

        usb_disc_configure_slot(&disc,
                                media_present ? image_slot : 0,
                                false,
                                media_present, read_only, size);
        disc_set_media(drive_index, &disc);
        usb_disc_inserted[drive_index] = media_present;
        usb_disc_drive_slot[drive_index] = media_present ? image_slot : USB_DISC_SLOT_NONE;
}

static void usb_disc_update_runtime_layout(void)
{
        uint8_t drive_slots[DISC_NUM_DRIVES];

        usb_disc_compose_layout(drive_slots);
        for (int drive_index = 1; drive_index < DISC_NUM_DRIVES; drive_index++) {
                uint8_t image_slot = drive_slots[drive_index];

                if (image_slot != USB_DISC_SLOT_NONE) {
                        usb_disc_apply_runtime_slot(drive_index, image_slot, true,
                                                    usb_msc_storage_image_read_only(image_slot),
                                                    usb_msc_storage_image_size(image_slot));
                } else if (usb_disc_inserted[drive_index]) {
                        usb_disc_apply_runtime_slot(drive_index, USB_DISC_SLOT_NONE,
                                                    false, true, 0);
                } else {
                        usb_disc_drive_slot[drive_index] = USB_DISC_SLOT_NONE;
                }
        }
}

static void poll_usb_removable_discs(void)
{
        static absolute_time_t enable_at;
        absolute_time_t now = get_absolute_time();

        if (!to_us_since_boot(enable_at))
                enable_at = delayed_by_ms(now, 5000);
        if (absolute_time_diff_us(enable_at, now) < 0)
                return;

        uint32_t eject_mask = umac_disc_consume_eject_mask();
        uint32_t media_generation = usb_msc_storage_media_generation();

        for (int drive_index = 1; drive_index < DISC_NUM_DRIVES; drive_index++) {
                if (eject_mask & (1u << drive_index)) {
                        uint8_t image_slot = usb_disc_drive_slot[drive_index];

                        if (usb_disc_inserted[drive_index] &&
                            image_slot != USB_DISC_SLOT_NONE &&
                            image_slot < USB_MSC_STORAGE_IMAGE_SLOTS) {
                                usb_disc_slot_ejected[image_slot] = true;
                                usb_disc_apply_runtime_slot(drive_index, USB_DISC_SLOT_NONE,
                                                            false, true, 0);
                        }
                }
        }

        if (media_generation == usb_msc_media_generation_seen)
                return;

        usb_msc_media_generation_seen = media_generation;
        if (!usb_msc_storage_mounted()) {
                usb_disc_clear_slot_ejected();
                for (int drive_index = 1; drive_index < DISC_NUM_DRIVES; drive_index++) {
                        if (usb_disc_inserted[drive_index])
                                usb_disc_apply_runtime_slot(drive_index, USB_DISC_SLOT_NONE,
                                                            false, true, 0);
                        else
                                usb_disc_drive_slot[drive_index] = USB_DISC_SLOT_NONE;
                }
                return;
        }

        usb_disc_clear_slot_ejected();
        usb_disc_update_runtime_layout();
}

static int      usb_disc_do_read(void *ctx, uint8_t *data, unsigned int offset, unsigned int len)
{
        uint8_t slot = (uint8_t)(uintptr_t)ctx;
        return usb_msc_storage_read_image(slot, data, offset, len);
}

static int      usb_disc_do_write(void *ctx, uint8_t *data, unsigned int offset, unsigned int len)
{
        uint8_t slot = (uint8_t)(uintptr_t)ctx;
        return usb_msc_storage_write_image(slot, data, offset, len);
}
#endif

static void     disc_setup(disc_descr_t discs[DISC_NUM_DRIVES])
{
        const char *disc0_ro_name = "umac0ro.img";
        const char *disc0_pattern = "umac0*.img";

        debug_disc_setup_stage = 1u;
#if USE_USB_MSC_STORAGE
        bool use_usb_boot_disc = false;

        usb_disc_init_removable_slots(discs);
        debug_disc_setup_stage = 2u;
        if (usb_startup_media_ready)
                use_usb_boot_disc = usb_disc_try_configure_boot_slot(discs);
        debug_disc_setup_stage = 3u;
        usb_disc_scan_initial_removable_slots(discs);
        debug_disc_setup_stage = 4u;

        if (use_usb_boot_disc)
                return;
#endif

#if USE_SD
        char *disc0_name;

        /* Mount SD filesystem */
        printf("Starting SPI/FatFS:\n");
        set_spi_dma_irq_channel(true, false);
        sd_card_t *pSD = sd_get_by_num(0);
        FRESULT fr = f_mount(&pSD->fatfs, pSD->pcName, 1);
        printf("  mount: %d\n", fr);
        if (fr != FR_OK) {
                printf("  error mounting disc: %s (%d)\n", FRESULT_str(fr), fr);
                goto no_sd;
        }

        /* Look for a disc image */
        DIR di = {0};
        FILINFO fi = {0};
        fr = f_findfirst(&di, &fi, "/", disc0_pattern);
        if (fr != FR_OK) {
                printf("  Can't find images %s: %s (%d)\n", disc0_pattern, FRESULT_str(fr), fr);
                goto no_sd;
        }
        disc0_name = fi.fname;
        f_closedir(&di);

        int read_only = !strcmp(disc0_name, disc0_ro_name);
        printf("  Opening %s (R%c)\n", disc0_name, read_only ? 'O' : 'W');

        /* Open image, set up disc info: */
        fr = f_open(&discfp, disc0_name, FA_OPEN_EXISTING | FA_READ | FA_WRITE);
        if (fr != FR_OK && fr != FR_EXIST) {
                printf("  *** Can't open %s: %s (%d)!\n", disc0_name, FRESULT_str(fr), fr);
                goto no_sd;
        } else {
                printf("  Opened, size 0x%x\n", f_size(&discfp));
                if (read_only)
                        printf("  (disc is read-only)\n");
                discs[0].base = 0; // Means use R/W ops
                discs[0].read_only = read_only;
                discs[0].fixed_media = 1;
                discs[0].media_present = 1;
                discs[0].size = f_size(&discfp);
                discs[0].op_ctx = &discfp;
                discs[0].op_read = disc_do_read;
                discs[0].op_write = disc_do_write;
        }

        /* FIXME: Other files can be stored on SD too, such as logging
         * and NVRAM storage.
         *
         * We could also implement a menu here to select an image,
         * writing text to the framebuffer and checking kbd_queue_*()
         * for user input.
         */
        return;

no_sd:
#endif
        /* If we don't find (or look for) an SD-based image, attempt
         * to use in-flash disc image:
         */
        printf("Using built-in flash image (%u bytes)\n", (unsigned int)sizeof(umac_disc));
        /* Present the embedded flash image to the guest as a writable
         * fixed-media disc: reads come from flash, writes go to spare PSRAM
         * until the next restart (disc_overlay.c), or are discarded without PSRAM. System 7 Finder refuses to process Startup Items
         * (and seems to get stuck in odd states) on a volume it sees as
         * hardware-write-protected, so we lie about the write protection
         * and throw the writes away. State is lost on reset, but that's
         * fine for an embedded test harness. */
        discs[0].base = NULL;
        discs[0].read_only = 0;
        discs[0].fixed_media = 1;
        discs[0].media_present = 1;
        discs[0].size = sizeof(umac_disc);
        discs[0].op_ctx = 0;
#if USE_PSRAM
        embedded_disc_overlay_init();
        discs[0].op_read = disc_overlay_read;
        discs[0].op_write = disc_overlay_write;
#else
        discs[0].op_read = embedded_disc_read;
        discs[0].op_write = embedded_disc_write;
#endif
}

/* Polling flat out kept core 0's code in the cache that the emulator needs: wait in on-chip memory between rounds */
volatile uint32_t core0_rest_us = 250;  /* between housekeeping rounds (30 before: 3 % slower Mac, twice the cache misses); can be changed over the debug port */

static void __no_inline_not_in_flash_func(core0_rest)(uint32_t us)
{
        uint32_t t0 = timer_hw->timerawl;

        while (timer_hw->timerawl - t0 < us)
                tight_loop_contents();
}

static void     core1_main();
#if USE_SD_DISKS
/* The second core's start on the notebook: first a look at the SD card for the start-up screen, then, when the first
 * core says so, the Mac. One life of this core for both: the card's driver ties its interrupt to the core that uses
 * it first, and a core that is reset loses its interrupt settings while the driver still thinks it is set up. */
static volatile bool core1_go;
static void     core1_entry()
{
        sd_disks_peek();
        while (!core1_go)
                busy_wait_us(500);
        core1_main();
}
#endif

static void     core1_main()
{
        disc_descr_t discs[DISC_NUM_DRIVES] = {0};

        debug_core1_stage = 1;
        disc_setup(discs);
#if USE_SD_DISKS
        sd_disks_init(umac_disc, sizeof(umac_disc));
#endif
        debug_core1_stage = 2;

        /* The ROM comes patched (tools/mkrom.c, umac's rom_patch()) for one RAM size: its reset vector says where it runs */
        if (sizeof(umac_rom) < MAC_PLUS_ROM_SIZE || ((uint32_t)umac_rom[5] << 16) != ROM_ADDR) {
                absolute_time_t last_log = 0;
                memset(umac_ram, 0, RAM_SIZE);
                video_init((uint32_t *)umac_ram);
                while (true) {
                        absolute_time_t now = get_absolute_time();
                        if (absolute_time_diff_us(last_log, now) >= 1000 * 1000) {
                                last_log = now;
                                printf("ROM image missing, incomplete (%u bytes) or patched for another MEMSIZE than %u. "
                                       "Provide incbin/umac-rom.h built from a patched Mac Plus ROM.\n",
                                       (unsigned int)sizeof(umac_rom), (unsigned int)UMAC_MEMSIZE);
                        }
                        tight_loop_contents();
                }
        }

        debug_core1_stage = 3;
        /* PSRAM retains data across CPU resets (it's external, stays
         * powered across soft resets). A prior bombed 68k image makes
         * every subsequent boot inherit the faulting opcode sequence
         * and re-trigger the same exception. Zero it explicitly — not
         * with plain memset(), because PSRAM is accessed through XIP
         * which can coalesce writes; walk with volatile stores and
         * read-back a few spots to confirm the backing store actually
         * flushed before we hand RAM to Musashi. */
        {
                /* Skip the framebuffer region so the boot splash painted
                 * from core 0 stays visible until the Mac ROM's own
                 * boot code draws over it (Happy Mac / Welcome splash).
                 * Otherwise there's a ~1 s black-screen flash between
                 * our splash and the ROM's first render. */
                const size_t fb_offset = umac_get_fb_offset();
                const size_t fb_bytes  = (size_t)DISP_WIDTH * DISP_HEIGHT / 8u;
                const uint32_t fb_off_w  = (uint32_t)(fb_offset / 4u);
                const uint32_t fb_end_w  = (uint32_t)((fb_offset + fb_bytes) / 4u);
                volatile uint32_t *p32 = (volatile uint32_t *)umac_ram;
                const uint32_t words = RAM_SIZE / 4u;
                for (uint32_t i = 0; i < words; i++) {
                        if (i >= fb_off_w && i < fb_end_w)
                                continue;
                        p32[i] = 0;
                }
                /* Spot-check a few widely-spaced addresses to ensure the
                 * writes made it out to PSRAM. Skip any spot-check hit
                 * that falls inside the framebuffer region since we
                 * deliberately left that non-zero (splash content). */
                bool ok = true;
                for (uint32_t off = 0; off < RAM_SIZE; off += 0x10000u) {
                        if (off >= fb_offset && off < fb_offset + fb_bytes)
                                continue;
                        if (((volatile uint8_t *)umac_ram)[off] != 0) {
                                ok = false;
                                break;
                        }
                }
                printf("PSRAM cleared %s (splash FB preserved)\n", ok ? "ok" : "VERIFY FAILED");
        }
        /* Boot-quiet LCD pause: stop core 0 from running lcd_stage_fill
         * (which reads PSRAM) while the 68k ROM is hammering PSRAM with
         * its ~25-30 s RAM test. Two concurrent QMI consumers at 100 MHz
         * is the suspected cause of intermittent Sad Mac on cold boot
         * (ROM RAM test reads back $FFFF instead of the test pattern).
         * The panel keeps displaying whatever was last loaded (boot
         * splash) until poll_umac sees the end of the test (about 10 s at
         * the notebook's speed); the 35 s are only the upper limit. */
        extern volatile uint32_t video_pause_until_us;
        video_pause_until_us = time_us_32() + 35u * 1000u * 1000u;
#if defined(VINTAGE_NOTEBOOK_RP2350B)
        wifi_link_init();               /* the Mac's modem port; powers the ESP32-C3 */
#endif
#if defined(VINTAGE_NOTEBOOK_RP2350B) && !defined(UMAC_PB100)   /* the PowerBook's ROM is 256 KB: it stays in flash */
        {
                /* The ROM is the code the Mac runs most: on-chip memory spares the cache that flash and PSRAM share */
                static uint8_t rom_fast[MAC_PLUS_ROM_SIZE] __attribute__((aligned(4)));

                memcpy(rom_fast, umac_rom, sizeof(rom_fast));
                umac_init(umac_ram, rom_fast, discs);
        }
#elif defined(UMAC_PB100)
        {
                /* The first half of the PowerBook's ROM is where 95 % of its ROM instructions come from (measured on the Pi):
                 * on-chip memory has room for exactly that half, and it spares the cache that flash and PSRAM share. */
                static uint8_t rom_fast[0x20000] __attribute__((aligned(4)));

                memcpy(rom_fast, umac_rom, sizeof(rom_fast));
                pb100_set_rom_low(rom_fast);
                umac_init(umac_ram, (void *)umac_rom, discs);
        }
#else
        umac_init(umac_ram, (void *)umac_rom, discs);
#endif
        debug_core1_stage = 4;
        audio_init();
        debug_core1_stage = 5;
        /* Keep core-1 bring-up free of stdio calls here; logging on this
         * path has stalled hardware before video init.
         */
        /* Video runs on core 1, i.e. IRQs/DMA are unaffected by
         * core 0's USB activity.
         */
        video_init((uint32_t *)(umac_ram + umac_get_fb_offset()));
        debug_core1_stage = 6;

        while (true) {
                debug_core1_loops++;
                debug_core1_stage = 7;
                poll_umac();
        }
}

#if USE_PSRAM && PICO_UMAC_PSRAM_STRESS_BOOT
struct psram_stress_state {
        uint8_t *base;
        uint32_t bytes;
        volatile uint32_t ready;
        volatile uint32_t stop;
        volatile uint32_t test_half;
        volatile uint32_t stream_loops;
        volatile uint32_t stream_crc;
        volatile uint32_t error;
        volatile uint32_t fail_pass;
        volatile uint32_t fail_phase;
        volatile uint32_t fail_addr;
        volatile uint32_t fail_expected;
        volatile uint32_t fail_actual;
};

static struct psram_stress_state psram_stress;

static uint32_t __not_in_flash_func(psram_stress_mix)(uint32_t x)
{
        x ^= x >> 16;
        x *= 0x7feb352du;
        x ^= x >> 15;
        x *= 0x846ca68bu;
        x ^= x >> 16;
        return x;
}

static uint32_t __not_in_flash_func(psram_stress_pattern)(uint32_t word_index,
                                                          uint32_t pass)
{
        return psram_stress_mix(word_index ^ (pass * 0x9e3779b9u)) ^
               (0xa5a50000u | (pass & 0xffffu));
}

static void __not_in_flash_func(psram_stress_record_error)(uint32_t pass,
                                                           uint32_t phase,
                                                           uint32_t addr,
                                                           uint32_t expected,
                                                           uint32_t actual)
{
        if (!psram_stress.error) {
                psram_stress.fail_pass = pass;
                psram_stress.fail_phase = phase;
                psram_stress.fail_addr = addr;
                psram_stress.fail_expected = expected;
                psram_stress.fail_actual = actual;
                psram_stress.error = 1;
        }
        psram_stress.stop = 1;
}

static void __not_in_flash_func(psram_stress_core1)(void)
{
        uint32_t acc = 0x13579bdfu;

        psram_stress.ready = 1;
        while (!psram_stress.stop) {
                uint32_t half = (psram_stress.test_half ^ 1u) & 1u;
                uint32_t half_bytes = psram_stress.bytes / 2u;
                volatile uint32_t *p =
                        (volatile uint32_t *)(psram_stress.base + half * half_bytes);
                uint32_t words = half_bytes / sizeof(uint32_t);

                for (uint32_t i = 0; i < words && !psram_stress.stop; i += 16u) {
                        acc ^= psram_stress_mix(p[i] + i + psram_stress.stream_loops);
                        if ((i & 0x3ffu) == 0)
                                psram_stress.stream_loops++;
                }
        }

        psram_stress.stream_crc = acc;
        while (true)
                tight_loop_contents();
}

static bool __not_in_flash_func(psram_stress_one_pass)(uint32_t pass)
{
        uint32_t half = pass & 1u;
        uint32_t half_bytes = psram_stress.bytes / 2u;
        uint32_t words = half_bytes / sizeof(uint32_t);
        uint32_t word_base = half * words;
        volatile uint32_t *p =
                (volatile uint32_t *)(psram_stress.base + half * half_bytes);
        volatile uint8_t *b = (volatile uint8_t *)(psram_stress.base + half * half_bytes);

        psram_stress.test_half = half;
        __compiler_memory_barrier();

        for (uint32_t i = 0; i < words && !psram_stress.stop; i++) {
                p[i] = psram_stress_pattern(word_base + i, pass);
        }
        __compiler_memory_barrier();
        for (uint32_t i = 0; i < words && !psram_stress.stop; i++) {
                uint32_t expected = psram_stress_pattern(word_base + i, pass);
                uint32_t actual = p[i];

                if (actual != expected) {
                        psram_stress_record_error(pass, 1u,
                                                  half * half_bytes + i * 4u,
                                                  expected, actual);
                        return false;
                }
        }

        for (uint32_t i = 0; i < words && !psram_stress.stop; i++) {
                p[i] = ~psram_stress_pattern(word_base + i, pass ^ 0x55aa55aau);
        }
        __compiler_memory_barrier();
        for (uint32_t i = 0; i < words && !psram_stress.stop; i++) {
                uint32_t expected = ~psram_stress_pattern(word_base + i,
                                                          pass ^ 0x55aa55aau);
                uint32_t actual = p[i];

                if (actual != expected) {
                        psram_stress_record_error(pass, 2u,
                                                  half * half_bytes + i * 4u,
                                                  expected, actual);
                        return false;
                }
        }

        for (uint32_t i = pass & 0xffu; i < half_bytes && !psram_stress.stop; i += 251u) {
                b[i] = (uint8_t)psram_stress_mix(i ^ pass);
        }
        __compiler_memory_barrier();
        for (uint32_t i = pass & 0xffu; i < half_bytes && !psram_stress.stop; i += 251u) {
                uint8_t expected = (uint8_t)psram_stress_mix(i ^ pass);
                uint8_t actual = b[i];

                if (actual != expected) {
                        psram_stress_record_error(pass, 3u,
                                                  half * half_bytes + i,
                                                  expected, actual);
                        return false;
                }
        }

        return !psram_stress.error;
}

static bool psram_run_boot_stress(uint8_t *base, uint32_t bytes)
{
        memset(&psram_stress, 0, sizeof(psram_stress));
        psram_stress.base = base;
        psram_stress.bytes = bytes & ~7u;
        __compiler_memory_barrier();

        printf("PSRAM stress begin sys=%u target=%u effective=%u duration_ms=%u\n",
               (unsigned int)clock_get_hz(clk_sys),
               (unsigned int)psram_target_sck_hz(),
               (unsigned int)psram_effective_sck_hz(),
               (unsigned int)PICO_UMAC_PSRAM_STRESS_BOOT_MS);

        multicore_reset_core1();
        sleep_ms(1);
        multicore_launch_core1(psram_stress_core1);

        absolute_time_t ready_deadline = make_timeout_time_ms(1000);
        while (!psram_stress.ready && !time_reached(ready_deadline))
                tight_loop_contents();
        if (!psram_stress.ready) {
                printf("PSRAM stress fail: core1 worker did not start\n");
                multicore_reset_core1();
                return false;
        }

        absolute_time_t stream_deadline = make_timeout_time_ms(1000);
        while (psram_stress.stream_loops < 4u && !time_reached(stream_deadline))
                tight_loop_contents();
        if (psram_stress.stream_loops < 4u) {
                printf("PSRAM stress fail: core1 worker did not stream PSRAM\n");
                psram_stress.stop = 1;
                sleep_ms(5);
                multicore_reset_core1();
                return false;
        }

        absolute_time_t deadline =
                make_timeout_time_ms(PICO_UMAC_PSRAM_STRESS_BOOT_MS);
        uint32_t pass = 0;
        while (!time_reached(deadline) && !psram_stress.error) {
                if (!psram_stress_one_pass(pass))
                        break;
                pass++;
        }

        psram_stress.stop = 1;
        sleep_ms(5);
        multicore_reset_core1();

        if (psram_stress.error) {
                printf("PSRAM stress FAIL pass=%u phase=%u addr=0x%06x expected=0x%08x actual=0x%08x stream_loops=%u crc=0x%08x\n",
                       (unsigned int)psram_stress.fail_pass,
                       (unsigned int)psram_stress.fail_phase,
                       (unsigned int)psram_stress.fail_addr,
                       (unsigned int)psram_stress.fail_expected,
                       (unsigned int)psram_stress.fail_actual,
                       (unsigned int)psram_stress.stream_loops,
                       (unsigned int)psram_stress.stream_crc);
                return false;
        }

        printf("PSRAM stress PASS passes=%u stream_loops=%u crc=0x%08x\n",
               (unsigned int)pass,
               (unsigned int)psram_stress.stream_loops,
               (unsigned int)psram_stress.stream_crc);
        return true;
}
#endif

int     main()
{
        vreg_set_voltage(PICO_UMAC_VREG_VOLTAGE);
        sleep_ms(2);
#if USE_PSRAM
        psram_prepare_flash_qmi_for_sys_clock(PICO_UMAC_SYS_CLOCK_KHZ * 1000u);
#endif
        set_sys_clock_khz(PICO_UMAC_SYS_CLOCK_KHZ, true);

	stdio_init_all();
        printf("Clock sys=%u Hz vreg=%u\n",
               (unsigned int)clock_get_hz(clk_sys),
               (unsigned int)vreg_get_voltage());
        log_reset_cause();
        io_init();
#if defined(VINTAGE_NOTEBOOK_RP2350B)
        /* RTC before core 1 starts: core 1's audio_hw_init() re-initialises I2C0 later. */
        i2c_init(i2c0, 100 * 1000);
        gpio_set_function(PICO_DEFAULT_I2C_SDA_PIN, GPIO_FUNC_I2C);
        gpio_set_function(PICO_DEFAULT_I2C_SCL_PIN, GPIO_FUNC_I2C);
        {
                /* The Mac's clock starts from the RTC chip when that holds a real time. */
                struct rv3028_time t;

                if (!rv3028_init(&t)) {
                        printf("RV-3028 not answering on I2C0 0x52\n");
                } else if (!rv3028_lost_power && t.year >= 2024 && t.year <= 2039 && t.month >= 1 && t.month <= 12 &&
                           t.day >= 1 && t.day <= 31) {         /* the Mac's count ends in February 2040 */
                        umac_rtc_set_seconds(rv3028_to_mac_seconds(&t));
                        rtc_sync_status.from_chip = 1;
                }
                rtc_sync_status.boot_seconds = umac_rtc_get_seconds();
        }
        power_monitor_init();
#endif

#if USE_USB_MSC_STORAGE
        usb_msc_storage_init();
#endif
        hid_mouse_init();

#if PICO_UMAC_USE_USB_CDC_CONSOLE
        usb_cdc_stdio_init();
        printf("USB CDC/host role switching enabled on USB_ID\n");
#endif

#if USE_PSRAM
        printf("Init PSRAM on GPIO%d\n", GPIO_PSRAM_CS);
        detected_psram_size = psram_init(GPIO_PSRAM_CS);
        printf("PSRAM detected: %u bytes\n", (unsigned int)detected_psram_size);
        printf("PSRAM QMI target=%u effective=%u div=%u flash_target=%u\n",
               (unsigned int)psram_target_sck_hz(),
               (unsigned int)psram_effective_sck_hz(),
               (unsigned int)psram_current_clkdiv(),
               (unsigned int)PICO_UMAC_FLASH_TARGET_SCK_HZ);
        if (detected_psram_size < RAM_SIZE) {
                printf("PSRAM is too small for configured MEMSIZE=%u KB (need %u bytes)\n",
                       (unsigned int)(RAM_SIZE / 1024),
                       (unsigned int)RAM_SIZE);
                while (true) {
                        poll_led_etc();
                        tight_loop_contents();
                }
        }
#if PICO_UMAC_PSRAM_STRESS_BOOT
        if (!psram_run_boot_stress(umac_ram, RAM_SIZE)) {
                while (true) {
                        poll_led_etc();
                        tight_loop_contents();
                }
        }
#endif
#endif

        /* Boot splash: paint an animated "Booting..." screen with live
         * system info (PSRAM/ROM/disc/USB state) directly into the Mac
         * framebuffer region of PSRAM and hand it to the LCD driver.
         * We drive the animation from a short busy loop that also
         * services usb_task() — this replaces the old blind 4-second
         * usb_disc_wait_for_startup_media(). Core 1's umac_init memsets
         * RAM to zero later and the Mac takes over the framebuffer;
         * this splash is throwaway. video_init is idempotent, so the
         * later call from core 1 just rebinds the FB pointer. */
        {
                size_t fb_offset = umac_get_fb_offset();
                uint32_t *fb = (uint32_t *)(umac_ram + fb_offset);
                struct boot_splash_status st = {
                        .psram_bytes    = detected_psram_size,
                        .flash_bytes    = (uint32_t)(sizeof(umac_disc) + sizeof(umac_rom)),
                        .disc_bytes     = (uint32_t)sizeof(umac_disc),
                        .rom_bytes      = (uint32_t)sizeof(umac_rom),
                        .mac_ram_bytes  = (uint32_t)RAM_SIZE,
                        .usb_hid_mounts = 0,
                        .usb_msc_present = false,
                        .elapsed_ms     = 0,
                        .frame_counter  = 0,
                        .stage_label    = "BOOTING",
                };

                absolute_time_t boot_t0 = get_absolute_time();
                video_init(fb);
#if USE_SD_DISKS
                /* the card is looked at on the other core while this one draws */
                sd_disks_boot.state = SD_BOOT_CHECKING;
                multicore_reset_core1();
                sleep_ms(1);
                multicore_launch_core1(core1_entry);
#define SPLASH_SD() do { st.sd_state = sd_disks_boot.state; st.sd_files = sd_disks_boot.files; st.sd_used = sd_disks_boot.used; \
                         st.sd_name[0] = (const char *)sd_disks_boot.name[0]; st.sd_name[1] = (const char *)sd_disks_boot.name[1]; } while (0)
#else
#define SPLASH_SD() do { } while (0)
#endif

                /* Animated wait loop: services USB so devices actually
                 * enumerate, repaints every ~100 ms, and honours the
                 * same attach-timer semantics as the old wait fn.
                 * 500 ms quiet window, 4000 ms extra if a device
                 * attaches mid-window (legacy behaviour). */
                const uint32_t quiet_ms  = 500;
#if USE_USB_MSC_STORAGE
                const uint32_t attach_ms = 4000;
#else
                /* No USB disk to wait for in this build (the notebook): its own hub attaching at every start made
                 * every start 4 s longer for nothing (2026-12-23). USB goes on being served after this screen. */
                const uint32_t attach_ms = quiet_ms;
#endif
                /* On a cold power-on, USB often enumerates during
                 * hid_mouse_init() before we reach this loop —
                 * usb_attach_events is already non-zero at entry so
                 * the "did attach happen during the window?" check
                 * below would never fire and the splash would only
                 * linger for quiet_ms. Seed attach_seen = 0 so an
                 * already-attached device is treated as a fresh
                 * attach and the window extends to attach_ms
                 * immediately, matching the behaviour on warm reset
                 * where enumeration happens inside the loop. */
                uint32_t attach_seen = 0;
                absolute_time_t until = usb_attach_events
                        ? make_timeout_time_ms(attach_ms)
                        : make_timeout_time_ms(quiet_ms);
                absolute_time_t next_paint = boot_t0;
                uint32_t frame = 0;
                bool usb_msc_ready = false;
                while (!time_reached(until)) {
                        usb_task();
                        uart_inject_poll();
                        poll_led_etc();
#if USE_USB_MSC_STORAGE
                        if (usb_msc_storage_image_open(0)) {
                                usb_msc_ready = true;
                                break;
                        }
                        if (usb_msc_storage_mounted())
                                st.usb_msc_present = true;
#endif
                        if (usb_attach_events != attach_seen) {
                                attach_seen = usb_attach_events;
                                until = make_timeout_time_ms(attach_ms);
                        }
                        absolute_time_t now = get_absolute_time();
                        if (time_reached(next_paint)) {
                                st.elapsed_ms = (uint32_t)(absolute_time_diff_us(boot_t0, now) / 1000);
                                st.frame_counter = frame++;
                                st.usb_hid_mounts = hid_mount_count;
                                st.stage_label = st.usb_msc_present
                                        ? "READING USB DISC"
                                        : (st.usb_hid_mounts
                                           ? "WAITING FOR STORAGE"
                                           : "WAITING FOR USB");
                                SPLASH_SD();
                                boot_splash_render(fb, DISP_WIDTH, DISP_HEIGHT, &st);
                                video_vsync(2);
                                next_paint = delayed_by_ms(now, 100);
                        }
                        sleep_ms(5);
                }

#if USE_SD_DISKS
                /* The card's answer belongs on the screen, and the core that asks must be through with the card's driver
                 * before it runs the Mac: wait for it, with the screen saying so. A card that has been in power for a
                 * while answers in a few tenths of a second. One asked right after power-on can take the driver many
                 * seconds (its commands are retried with 2 s waits): pb16 gave up after 4 s and reset that core, and
                 * the start then stayed on this screen. 60 s here only so that a card that never answers does not hold the screen for ever. */
                for (absolute_time_t sd_until = make_timeout_time_ms(60000);
                     sd_disks_boot.state == SD_BOOT_CHECKING && !time_reached(sd_until);) {
                        usb_task();
                        poll_led_etc();
                        st.elapsed_ms = (uint32_t)(absolute_time_diff_us(boot_t0, get_absolute_time()) / 1000);
                        st.frame_counter = frame++;
                        st.stage_label = "WAITING FOR SD CARD";
                        SPLASH_SD();
                        boot_splash_render(fb, DISP_WIDTH, DISP_HEIGHT, &st);
                        video_vsync(2);
                        sleep_ms(50);
                }
#endif
                SPLASH_SD();
                /* Final "launching" frame before handing off. */
                st.elapsed_ms = (uint32_t)(absolute_time_diff_us(boot_t0, get_absolute_time()) / 1000);
                st.frame_counter = frame;
                st.usb_hid_mounts = hid_mount_count;
                st.stage_label = "LAUNCHING MAC";
                boot_splash_render(fb, DISP_WIDTH, DISP_HEIGHT, &st);
                video_vsync(2);

#if USE_USB_MSC_STORAGE
                usb_startup_media_ready = usb_msc_ready;
#endif
        }

	printf("Resetting core 1\n");
        debug_core1_stage = 0;
        debug_core1_loops = 0;
        debug_video_init_stage = 0;
        debug_lcd_frames_sent = 0;
        debug_lcd_frames_skipped_busy = 0;
        debug_lcd_last_ack = 0;
#if USE_SD_DISKS
        /* The core that looks at the card carries on into the Mac, whether the card has answered by now or not. It is
         * never reset here (pb16 did that when the card took more than 4 s: the core would have been stopped in the
         * middle of the card's driver, holding its lock, and the Mac's first use of the card would then wait for ever:
         * a start that stays on this screen). A slow card only makes the Mac start that much later. */
        printf("Core 1 goes on to the Mac%s\n", sd_disks_boot.state == SD_BOOT_CHECKING ? " when the card has answered" : "");
        core1_go = true;
#else
        multicore_reset_core1();
        sleep_ms(1);
        printf("Launching core 1\n");
        multicore_launch_core1(core1_main);
        printf("Core 1 launch requested\n");
#endif

        /* This happens on core 0: */
        extern volatile uint32_t shared_pending_lcd_vsyncs;
	while (true) {
                usb_task();
                uart_inject_poll();
                poll_led_etc();

                /* Core-0 offload: run audio_task every iteration (its
                 * first action is to restart I2S DMA if the buffer
                 * drained — that kick must happen much more often than
                 * the guest's 60 Hz audio_vsync, or DMA stalls). Then
                 * drain the shared LCD vsync counter and push a frame
                 * if any ticks accumulated. */
                audio_task();

#if defined(VINTAGE_NOTEBOOK_RP2350B)
                extern void video_task(void);
                video_task();                   /* paces itself on the panel (video_ls060.c, LCD_TEARFREE) */
                shared_pending_lcd_vsyncs = 0;
#endif
                uint32_t lcd_pending = shared_pending_lcd_vsyncs;
                if (lcd_pending) {
                        shared_pending_lcd_vsyncs = 0;
                        /* Diagnostic: set to 1 to skip the LCD push and
                         * eliminate Core 0's big PSRAM-read burst, to
                         * measure how much the QMI contention contributes
                         * to Core 1's Musashi stalls. Normal builds: 0. */
#define DIAG_SKIP_LCD_PUSH      0
#if !DIAG_SKIP_LCD_PUSH
                        video_vsync(lcd_pending);
#endif
                }

#if defined(VINTAGE_NOTEBOOK_RP2350B)
                core0_rest(core0_rest_us);
#else
                tight_loop_contents();
#endif
	}

	return 0;
}
