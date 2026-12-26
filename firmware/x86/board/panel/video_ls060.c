/* Sharp LS060S2UD01 parallel LCD output
 *
 * The panel is driven in 8-bit host-bus mode. Commands, register parameters,
 * and image data use D7:0; image data is packed as 2-bit pixels and transferred
 * to the panel RAM with LDIMG, then latched to pixels with DISP.
 */

#include <stdio.h>
#include <inttypes.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/structs/sio.h"
#include "hardware/sync.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "pico/time.h"

#include "hw.h"
#include "video.h"
#include "lcd_ls060.pio.h"
#if defined(VINTAGE_NOTEBOOK_RP2350B)
#include "power_monitor.h"
#include "menubar_battery.h"
#include "wifi_link.h"
#endif

#if GREY
#include "grey_panel.h"          /* the PC only: 2 bits a dot, grey_panel.inc */
#endif
#if (DISP_WIDTH > 800) || (DISP_HEIGHT > 600)
#error "The LS060 backend supports framebuffers up to 800x600"
#endif

#if (DISP_WIDTH & 7)
#error "The LS060 backend requires framebuffer widths divisible by 8"
#endif

#ifndef PICO_UMAC_LCD_PIO_TARGET_HZ
#define PICO_UMAC_LCD_PIO_TARGET_HZ 40000000u
#endif

#define LCD_CMD_NORMAL          0x02u
#define LCD_CMD_STBY            0x04u   /* LCP-1310002 section 8 OFF sequence */
#define LCD_CMD_DISPDIR         0x28u
#define LCD_CMD_DITHER          0x2bu
#define LCD_CMD_PRTCLSEL        0x2cu
#define LCD_CMD_MOVIE           0x2du
#define LCD_CMD_FLOAD           0x2eu
#define LCD_CMD_LDIMG           0x20u
#define LCD_CMD_DISP            0x33u
#define LCD_CMD_VOLTAGE_SETUP   0x68u

/*
 * The panel is 600x800 physically, but the controller's rotated landscape mode
 * is a much better fit for the Mac framebuffer and matches the known-good
 * Arduino LS060 reference, which drives the RAM as 800x600 in landscape.
 */
#define LCD_LOGICAL_WIDTH       800u
#define LCD_LOGICAL_HEIGHT      600u
#if defined(VINTAGE_NOTEBOOK_RP2350B) && ((DISP_WIDTH == 800 && DISP_HEIGHT == 600) || defined(UMAC_PB100))
/* The panel has one picture memory and copies it to the glass gate line by gate line (800 lines of 600 pixels, the long side of our
 * landscape picture). A picture written across that, as the controller's 90 degree turn needs, crosses the scan and tears at the
 * same place every frame. So the firmware turns the picture itself and writes it in the scan's own order, always behind the scan
 * and in step with the panel: see lcd_movie_poll(). */
#define LCD_TEARFREE            1
#define LCD_ROTATION_MODE       0x00u
#else
#define LCD_TEARFREE            0
#define LCD_ROTATION_MODE       0x01u
#endif
#define LCD_MOVIE_MODE          0x01u
#define LCD_FLOAD_MODE          0x01u
/* 1 bit per pixel host protocol — each Mac framebuffer byte (8 mono pixels)
 * maps directly to one panel byte after polarity inversion. The "WORD" units
 * below are uint16_t-sized for the SIO path (lcd_write_pixel_word writes 2
 * bytes per call) while the DMA staging buffer is plain uint8_t. */
#define LCD_PIXELS_PER_WORD     16u
#define LCD_WORDS_PER_LINE      (LCD_LOGICAL_WIDTH / LCD_PIXELS_PER_WORD)
#define LCD_TOTAL_WORDS         ((LCD_LOGICAL_WIDTH * LCD_LOGICAL_HEIGHT) / LCD_PIXELS_PER_WORD)
#define LCD_BYTES_PER_LINE      (LCD_LOGICAL_WIDTH / 8u)
#define LCD_TOTAL_BYTES         ((LCD_LOGICAL_WIDTH * LCD_LOGICAL_HEIGHT) / 8u)
/* Panel data polarity: 1 = white (no field), 0 = black. Mac convention is the
 * opposite (0 = white, 1 = black) so the frame path inverts every byte. */
#define LCD_CLEAR_WORD          0xffffu
#define LCD_CLEAR_BYTE          0xffu
#define LCD_ACK_TIMEOUT_MS      80u
#define LCD_OVSYNC_TIMEOUT_MS   250u
#define LCD_SELFTEST_MS         120u

#define LCD_IMAGE_X             ((LCD_LOGICAL_WIDTH - DISP_WIDTH) / 2u)
#define LCD_IMAGE_Y             ((LCD_LOGICAL_HEIGHT - DISP_HEIGHT) / 2u)
#define LCD_LEFT_PAD_WORDS      (LCD_IMAGE_X / LCD_PIXELS_PER_WORD)
#define LCD_RIGHT_PAD_WORDS     ((LCD_LOGICAL_WIDTH - LCD_IMAGE_X - DISP_WIDTH) / LCD_PIXELS_PER_WORD)
#define LCD_LEFT_PAD_BYTES      (LCD_IMAGE_X / 8u)
#define LCD_RIGHT_PAD_BYTES     ((LCD_LOGICAL_WIDTH - LCD_IMAGE_X - DISP_WIDTH) / 8u)
#define LCD_TOP_PAD_LINES       LCD_IMAGE_Y
#define LCD_BOTTOM_PAD_LINES    (LCD_LOGICAL_HEIGHT - LCD_IMAGE_Y - DISP_HEIGHT)
#define LCD_FB_BYTES_PER_LINE   (DISP_WIDTH / 8u)

#define LCD_BUSSEL_LEVEL        0u
/* Datasheet table 10-1, BUSSEL=L row: PRTCLSEL[2:0]=000 → 1 bit/pixel
 * on the 8-bit host bus. D[15:8] are fixed at L (configured as inputs in
 * lcd_gpio_init below). */
#define LCD_PROTOCOL_MODE       0x00u
#define LCD_DATA_PIN_COUNT      8u
#define LCD_DATA_LAST_PIN       GPIO_LCD_D7
#define LCD_DATA_VALUE_MASK     0xffu

#if PICO_UMAC_LCD_PIO_TARGET_HZ > 0
#define LCD_PIO_TARGET_HZ       ((float)PICO_UMAC_LCD_PIO_TARGET_HZ)
#else
#define LCD_PIO_TARGET_HZ       40000000.0f
#endif

static uint32_t *video_framebuffer;
static volatile uint32_t lcd_ovsync_edges;

/* Boot-quiet gate. Set non-zero by core 1 right before umac_init so the
 * core-0 LCD path stops issuing PSRAM reads from lcd_stage_fill while
 * the 68k ROM is hammering PSRAM with its RAM test (~25-30 s in our
 * 4 MB MEMSIZE config). Holds the value of time_us_32() at which the
 * pause expires. video_vsync returns early while time_us_32() is
 * before this deadline. The LCD shows whatever was last loaded
 * (typically the boot splash) for the duration. */
volatile uint32_t video_pause_until_us = 0;
volatile uint32_t debug_lcd_frames_sent;
volatile uint32_t debug_lcd_frames_skipped_busy;
volatile uint32_t debug_lcd_last_ack;
volatile uint32_t debug_video_init_stage;
static bool lcd_use_movie_mode;
static const bool video_runtime_diag = false;

/* Keep the core-1 panel path free of stdio. We already saw core-1 logging
 * stall bring-up in audio; the LCD init path has the same failure mode.
 */
#define VIDEO_LOG(...) do {} while (0)

/* PIO + DMA frame-push state.
 *
 * lcd_stage_frame is a 1-bpp staging frame in panel byte order: each
 * uint8_t holds 8 pixels, MSB-first, with Mac polarity inverted (Mac
 * 0 = white → panel 0xff). For 800x600 == panel native there is no
 * padding, so lcd_stage_fill collapses to a memcpy-with-inversion.
 * DMA streams the buffer to the PIO TX FIFO as 32-bit reads (autopull
 * shifts right and emits the low byte first, which matches the
 * little-endian memory layout, so panel pixels go out in
 * left-to-right order with no per-word swap). */
#define LCD_DMA_ENABLED 1

static PIO      lcd_pio = pio0;
static uint     lcd_pio_sm;
static uint     lcd_pio_offset;
static int      lcd_dma_chan = -1;
static bool     lcd_pio_dma_ready = false;
/* Double-buffered staging: one buffer is fed to PIO via DMA in the
 * background while the CPU fills the next framebuffer into the other.
 * In 1-bpp mode each buffer is 60 KiB (LCD_TOTAL_BYTES = 60 000), so
 * the pair costs 120 KiB of SRAM (down from 240 KiB in the previous
 * 2-bpp configuration). */
static uint8_t  lcd_stage_a[LCD_TOTAL_BYTES]
        __attribute__((aligned(4)));
#if !LCD_TEARFREE
static uint8_t  lcd_stage_b[LCD_TOTAL_BYTES]
        __attribute__((aligned(4)));
#endif
#if !LCD_TEARFREE
static uint8_t *lcd_stage_front;  /* DMA read source */
static uint8_t *lcd_stage_back;   /* CPU fill target */
static bool     lcd_frame_in_flight = false;
#endif

static const uint64_t lcd_data_mask =
        (((1ull << LCD_DATA_PIN_COUNT) - 1ull) << GPIO_LCD_D0);
static const uint32_t lcd_cs_mask = 1u << GPIO_LCD_CS;
static const uint32_t lcd_rs_mask = 1u << GPIO_LCD_RS;
static const uint32_t lcd_wr_mask = 1u << GPIO_LCD_WR;

static void lcd_delay_ms(uint32_t delay_ms)
{
        busy_wait_ms(delay_ms);
}

/* LS060S2UD01 Table 7-1 for the SIO (bit-banged) writes: tAS 50 ns, tAH 10 ns, tCPLW 40 ns, tDS 30 ns,
 * tCYCW 250 ns. At 300 MHz the compiler puts CS/RS and WR stores one cycle (3.3 ns) apart, so wait explicitly. */
#define LCD_NS_TO_CYCLES(ns)    ((uint32_t)(((uint64_t)(ns) * PICO_UMAC_SYS_CLOCK_KHZ + 999999u) / 1000000u))
#define lcd_wait_ns(ns)         busy_wait_at_least_cycles(LCD_NS_TO_CYCLES(ns))

static inline void __not_in_flash_func(lcd_set_data_bus)(uint16_t data)
{
        gpio_put_masked64(lcd_data_mask,
                          (uint64_t)(data & LCD_DATA_VALUE_MASK) << GPIO_LCD_D0);
}

/* Command / small-byte writes all go through SIO bit-bang. The PIO
 * + DMA path is only used for the high-volume pixel flood inside
 * lcd_write_full_frame_dma(). */
static inline void __not_in_flash_func(lcd_write_host_value)(uint16_t data)
{
        sio_hw->gpio_clr = lcd_wr_mask;
        lcd_set_data_bus(data);
        lcd_wait_ns(50);                        /* tCPLW 40, tDS 30 */
        sio_hw->gpio_set = lcd_wr_mask;
        lcd_wait_ns(200);                       /* tCPHW 40, tAH 10, and tCYCW 250 to the next write */
}

static inline void __not_in_flash_func(lcd_write_pixel_word)(uint16_t data)
{
        lcd_write_host_value(data >> 8);
        lcd_write_host_value(data);
}

static inline void lcd_start_command(uint8_t cmd)
{
        sio_hw->gpio_clr = lcd_cs_mask | lcd_rs_mask;
        lcd_wait_ns(60);                        /* tAS 50: CSB / RS low before WR falls */
        lcd_write_host_value(cmd);
        sio_hw->gpio_set = lcd_rs_mask;
        lcd_wait_ns(60);                        /* tAS 50: RS high before the first data WR */
}

static inline void lcd_finish_command(void)
{
        lcd_wait_ns(20);                        /* tAH 10 after the last WR rise */
        sio_hw->gpio_set = lcd_cs_mask;
}

static void __not_in_flash_func(lcd_ovsync_irq)(uint gpio, uint32_t events)
{
        if ((gpio == GPIO_LCD_OVSYNC) && (events & GPIO_IRQ_EDGE_RISE)) {
                lcd_ovsync_edges++;
        }
}

static void lcd_enable_ovsync_irq(void)
{
        gpio_set_irq_enabled_with_callback(GPIO_LCD_OVSYNC, GPIO_IRQ_EDGE_RISE, true,
                                           &lcd_ovsync_irq);
}

static void lcd_write_params(uint8_t cmd, const uint8_t *params, size_t count)
{
        lcd_start_command(cmd);
        while (count--) {
                lcd_write_host_value(*params++);
        }
        lcd_finish_command();
}

static void lcd_write_u8(uint8_t cmd, uint8_t value)
{
        lcd_write_params(cmd, &value, 1);
}

static void __not_in_flash_func(lcd_write_repeat_word)(uint16_t value, size_t count)
{
        size_t index = 0;

        debug_video_init_stage = 0x830;
        while (count--) {
                lcd_write_pixel_word(value);
                if (index == 0) {
                        debug_video_init_stage = 0x831;
                } else if (index == 255) {
                        debug_video_init_stage = 0x832;
                } else if (index == 4095) {
                        debug_video_init_stage = 0x833;
                }
                index++;
        }
        debug_video_init_stage = 0x83f;
}

static void __not_in_flash_func(lcd_write_frame_line)(const uint8_t *src)
{
        /* 1-bpp mode: each Mac framebuffer byte is 8 mono pixels in
         * MSB-first order, matching the panel's D7..D0 wire order
         * (datasheet table ①). Invert per-byte for Mac (0=white) →
         * panel (1=white) polarity. lcd_write_pixel_word emits the
         * high byte first, so pack the lower-address Mac byte into
         * the high half. LCD_FB_BYTES_PER_LINE is even for any
         * DISP_WIDTH that is a multiple of 16. */
        for (size_t i = 0; i + 1 < LCD_FB_BYTES_PER_LINE; i += 2) {
                uint16_t hi = (uint16_t)(uint8_t)~src[i];
                uint16_t lo = (uint16_t)(uint8_t)~src[i + 1];
                lcd_write_pixel_word((hi << 8) | lo);
        }
}

static void lcd_log_status(const char *tag)
{
        (void)tag;
}

static bool lcd_wait_ack_cycle(const char *tag)
{
        absolute_time_t start = get_absolute_time();
        bool last_ovsync = gpio_get(GPIO_LCD_OVSYNC);
        unsigned int ovsync_edges = 0;
        bool saw_low = !gpio_get(GPIO_LCD_ACK);

        while (!saw_low) {
                bool ack = gpio_get(GPIO_LCD_ACK);
                bool ovsync = gpio_get(GPIO_LCD_OVSYNC);
                if (ovsync != last_ovsync) {
                        last_ovsync = ovsync;
                        ovsync_edges++;
                }

                if (!ack) {
                        saw_low = true;
                        break;
                }

                if (absolute_time_diff_us(start, get_absolute_time()) >=
                    (int64_t)LCD_ACK_TIMEOUT_MS * 1000) {
                        VIDEO_LOG("LCD ACK never went active after %s: ACK=%d OVSYNC=%d edges=%u\n",
                                  tag,
                                  gpio_get(GPIO_LCD_ACK) ? 1 : 0,
                                  gpio_get(GPIO_LCD_OVSYNC) ? 1 : 0,
                                  ovsync_edges);
                        return false;
                }
                tight_loop_contents();
        }

        while (!gpio_get(GPIO_LCD_ACK)) {
                bool ovsync = gpio_get(GPIO_LCD_OVSYNC);
                if (ovsync != last_ovsync) {
                        last_ovsync = ovsync;
                        ovsync_edges++;
                }

                if (absolute_time_diff_us(start, get_absolute_time()) >=
                    (int64_t)LCD_ACK_TIMEOUT_MS * 1000) {
                        VIDEO_LOG("LCD ACK stuck active after %s: ACK=%d OVSYNC=%d edges=%u\n",
                                  tag,
                                  gpio_get(GPIO_LCD_ACK) ? 1 : 0,
                                  gpio_get(GPIO_LCD_OVSYNC) ? 1 : 0,
                                  ovsync_edges);
                        return false;
                }
                tight_loop_contents();
        }

        return true;
}

static bool lcd_wait_ovsync_pulse(const char *tag, uint32_t timeout_ms)
{
        absolute_time_t start = get_absolute_time();
        uint32_t start_edges = lcd_ovsync_edges;

        while (lcd_ovsync_edges == start_edges) {
                if (absolute_time_diff_us(start, get_absolute_time()) >=
                    (int64_t)timeout_ms * 1000) {
                        VIDEO_LOG("LCD OVSYNC timeout after %s: ACK=%d OVSYNC=%d edges=%" PRIu32 "\n",
                                  tag,
                                  gpio_get(GPIO_LCD_ACK) ? 1 : 0,
                                  gpio_get(GPIO_LCD_OVSYNC) ? 1 : 0,
                                  lcd_ovsync_edges);
                        return false;
                }
                tight_loop_contents();
        }

        return true;
}

static void lcd_transfer_display(void)
{
        lcd_start_command(LCD_CMD_DISP);
        lcd_finish_command();
        lcd_wait_ack_cycle("DISP");
}

/* Lightweight DISP for the manual-pacing path: fire the command
 * and return immediately. The 33 ms wall-clock interval between
 * frames is enough for the panel to finish its internal RAM→pixel
 * transfer before the next LDIMG starts. The old lcd_transfer_display
 * above used to block on a full ACK cycle, which matters when the
 * panel is in a mode where ACK toggles reliably — in manual-DISP
 * mode it doesn't, so the ACK wait just times out and burns time. */
static inline void lcd_transfer_display_fast(void)
{
        lcd_start_command(LCD_CMD_DISP);
        lcd_finish_command();
}

static void lcd_fill_screen_manual(uint16_t word)
{
        debug_video_init_stage = 0x82;
        lcd_start_command(LCD_CMD_LDIMG);
        debug_video_init_stage = 0x83;
        lcd_write_repeat_word(word, LCD_TOTAL_WORDS);
        debug_video_init_stage = 0x84;
        lcd_finish_command();
        debug_video_init_stage = 0x85;
        lcd_transfer_display();
        debug_video_init_stage = 0x86;
}

/* Bit-bang fallback: writes one full frame through the SIO host-bus path.
 * Used only if PIO/DMA init failed (lcd_pio_dma_ready stays false),
 * or during panel self-test before the PIO state machine is armed. */
static void __not_in_flash_func(lcd_write_full_frame_sio)(void)
{
        lcd_start_command(LCD_CMD_LDIMG);

        for (unsigned int y = 0; y < LCD_TOP_PAD_LINES; y++) {
                lcd_write_repeat_word(LCD_CLEAR_WORD, LCD_WORDS_PER_LINE);
        }

        for (unsigned int y = 0; y < DISP_HEIGHT; y++) {
                const uint8_t *src = ((const uint8_t *)video_framebuffer) +
                        (y * LCD_FB_BYTES_PER_LINE);

                lcd_write_repeat_word(LCD_CLEAR_WORD, LCD_LEFT_PAD_WORDS);
                lcd_write_frame_line(src);
                lcd_write_repeat_word(LCD_CLEAR_WORD, LCD_RIGHT_PAD_WORDS);
        }

        for (unsigned int y = 0; y < LCD_BOTTOM_PAD_LINES; y++) {
                lcd_write_repeat_word(LCD_CLEAR_WORD, LCD_WORDS_PER_LINE);
        }

        lcd_finish_command();
}

/* Fill the staging buffer with the current Mac framebuffer in 1-bpp panel
 * format (one byte per 8 pixels, MSB-first, polarity-inverted). For
 * DISP_WIDTH == LCD_LOGICAL_WIDTH and DISP_HEIGHT == LCD_LOGICAL_HEIGHT
 * the padding loops collapse to no-ops and the inner loop is the entire
 * cost — ~60 KiB of byte writes through the cache, sub-millisecond on
 * this CPU. */
#if LCD_TEARFREE
#define GROUPS  (DISP_HEIGHT / 8u)                      /* the picture in strips of 8 rows */
#define GROUP_B LCD_FB_BYTES_PER_LINE
#define BAR_GROUPS 3u                                   /* the menu bar, where the battery reading is drawn */
#define GATE_B  (LCD_LOGICAL_HEIGHT / 8u)               /* bytes in a gate line */
/* A picture smaller than the panel (the PowerBook 100's own 640x400) sits in the middle: GATE_X0 gate lines to its left, GROUP_G0
 * strips of 8 rows above it. The staging frame starts as zeros and nothing else writes there, so the border is black. */
#define GATE_X0 ((LCD_LOGICAL_WIDTH - DISP_WIDTH) / 2u)
#define GROUP_G0 ((LCD_LOGICAL_HEIGHT - DISP_HEIGHT) / 16u)
extern volatile uint8_t umac_fb_dirty[128];
extern volatile uint32_t debug_core1_stage;
volatile uint32_t lcd_upside_down;                      /* 1: panel mounted the other way round (cable on the left) */

/* 8 rows of the Mac's picture -> 8 bits in each of the 800 gate lines. Cable on the right, seen from the front: gate line 1 is the
 * left edge, and its first pixel is at the bottom. */
static void __not_in_flash_func(lcd_turn_group)(uint8_t *dst, const uint32_t *rows, unsigned int g)
{
        const uint8_t *in = (const uint8_t *)rows;
        bool flip = lcd_upside_down;
        uint8_t *out = dst + (flip ? (799u - GATE_X0) * GATE_B + g + GROUP_G0 : GATE_X0 * GATE_B + GATE_B - 1u - g - GROUP_G0);
        int step = flip ? -(int)GATE_B : (int)GATE_B;

        for (unsigned int c = 0; c < GROUP_B; c++, in++) {
                uint32_t x, y, t;

                /* row 7 on top, so that it lands in the most significant bit (flip: row 0) */
                if (flip) {
                        x = (uint32_t)in[0] << 24 | (uint32_t)in[GROUP_B] << 16 | (uint32_t)in[2 * GROUP_B] << 8 | in[3 * GROUP_B];
                        y = (uint32_t)in[4 * GROUP_B] << 24 | (uint32_t)in[5 * GROUP_B] << 16 | (uint32_t)in[6 * GROUP_B] << 8 | in[7 * GROUP_B];
                } else {
                        x = (uint32_t)in[7 * GROUP_B] << 24 | (uint32_t)in[6 * GROUP_B] << 16 | (uint32_t)in[5 * GROUP_B] << 8 | in[4 * GROUP_B];
                        y = (uint32_t)in[3 * GROUP_B] << 24 | (uint32_t)in[2 * GROUP_B] << 16 | (uint32_t)in[GROUP_B] << 8 | in[0];
                }
                t = (x ^ (x >> 7)) & 0x00AA00AAu; x ^= t ^ (t << 7);
                t = (y ^ (y >> 7)) & 0x00AA00AAu; y ^= t ^ (t << 7);
                t = (x ^ (x >> 14)) & 0x0000CCCCu; x ^= t ^ (t << 14);
                t = (y ^ (y >> 14)) & 0x0000CCCCu; y ^= t ^ (t << 14);
                t = (x & 0xF0F0F0F0u) | ((y >> 4) & 0x0F0F0F0Fu);
                y = ((x << 4) & 0xF0F0F0F0u) | (y & 0x0F0F0F0Fu);
                out[0] = (uint8_t)(t >> 24); out += step;
                out[0] = (uint8_t)(t >> 16); out += step;
                out[0] = (uint8_t)(t >> 8);  out += step;
                out[0] = (uint8_t)t;         out += step;
                out[0] = (uint8_t)(y >> 24); out += step;
                out[0] = (uint8_t)(y >> 16); out += step;
                out[0] = (uint8_t)(y >> 8);  out += step;
                out[0] = (uint8_t)y;         out += step;
        }
}

/* Reading the whole screen from PSRAM for every picture threw everything else out of the 16 KB cache the emulator lives on. So copy
 * only the strips the Mac wrote to (umac_fb_dirty, set in umac's cpu_write_*), the menu bar (the battery reading is drawn over it
 * here) and two more strips per picture in turn, which catches anything written another way within about a second. */
static void __not_in_flash_func(lcd_stage_fill)(uint8_t *dst)
{
        static uint32_t bar[BAR_GROUPS * GROUP_B * 8u / 4u];
        static unsigned int turn;
        static uint32_t turned = ~0u;
        uint8_t now[GROUPS];
        bool all = debug_core1_stage < 7u || turned != lcd_upside_down; /* splash: somebody else is drawing */
#ifdef UMAC_PB100
        /* asleep or shut down (the Mac's own Sleep and Shut Down, umac pb100.c): the panel goes black until a key wakes it */
        extern int pb100_power_state(void);
        static bool was_dark;
        bool dark = debug_core1_stage >= 7u && pb100_power_state() != 0;

        all = all || dark != was_dark;
        was_dark = dark;
#else
        const bool dark = false;
#endif

        turned = lcd_upside_down;
        for (unsigned int g = 0; g < GROUPS; g++)
                now[g] = all || g < BAR_GROUPS || g / 2u == turn;
        if (++turn > GROUPS / 2u)
                turn = 0;
        for (unsigned int b = 0; b < 128u; b++)
                if (umac_fb_dirty[b]) {
                        unsigned int from = b ? b * 512u - 4u : 0u, to = b * 512u + 511u;

                        umac_fb_dirty[b] = 0;
                        for (unsigned int g = from / (8u * GROUP_B); g <= to / (8u * GROUP_B) && g < GROUPS; g++)
                                now[g] = 1;
                }
        __dmb();
        for (unsigned int g = 0; g < GROUPS; g++) {
                static uint32_t one[GROUP_B * 8u / 4u];
                uint32_t *d = g < BAR_GROUPS ? bar + g * GROUP_B * 2u : one;
                const uint32_t *f = (const uint32_t *)((const uint8_t *)video_framebuffer + g * 8u * GROUP_B);

                if (!now[g])
                        continue;
                for (unsigned int n = 0; n < GROUP_B * 2u; n++)
                        d[n] = dark ? 0u : ~f[n];
                if (g >= BAR_GROUPS)
                        lcd_turn_group(dst, d, g);
                else if (g == BAR_GROUPS - 1u) {
#if !defined(UMAC_PB100) || DISP_WIDTH == 800     /* the strip is laid out for an 800-dot menu bar */
                        menubar_status_draw((uint8_t *)bar, power_monitor_cell_shown(0), power_monitor_cell_shown(1), wifi_link_bars());
#endif
                        for (unsigned int k = 0; k < BAR_GROUPS; k++)
                                lcd_turn_group(dst, bar + k * GROUP_B * 2u, k);
                }
        }
}
#else
static void __not_in_flash_func(lcd_stage_fill)(uint8_t *dst)
{
        uint8_t *p = dst;

        for (unsigned int y = 0; y < LCD_TOP_PAD_LINES; y++) {
                for (unsigned int x = 0; x < LCD_BYTES_PER_LINE; x++) {
                        *p++ = LCD_CLEAR_BYTE;
                }
        }

        for (unsigned int y = 0; y < DISP_HEIGHT; y++) {
                const uint8_t *src = ((const uint8_t *)video_framebuffer) +
                        (y * LCD_FB_BYTES_PER_LINE);

                for (unsigned int x = 0; x < LCD_LEFT_PAD_BYTES; x++) {
                        *p++ = LCD_CLEAR_BYTE;
                }
                for (size_t i = 0; i < LCD_FB_BYTES_PER_LINE; i++) {
                        *p++ = (uint8_t)~src[i];
                }
                for (unsigned int x = 0; x < LCD_RIGHT_PAD_BYTES; x++) {
                        *p++ = LCD_CLEAR_BYTE;
                }
        }

        for (unsigned int y = 0; y < LCD_BOTTOM_PAD_LINES; y++) {
                for (unsigned int x = 0; x < LCD_BYTES_PER_LINE; x++) {
                        *p++ = LCD_CLEAR_BYTE;
                }
        }
}

#endif

/* WR and the active data pins are shared between SIO (for command framing) and
 * PIO (for the high-volume pixel flood). These helpers flip the pin
 * mux on demand. `gpio_set_function` does not disturb the current
 * output register, so WR does not glitch as long as SIO leaves it
 * high before handing over and PIO leaves it high when done.
 *
 * CRITICAL: the PIO instance the SDK actually chose (via
 * pio_claim_free_sm_and_add_program_for_gpio_range) may NOT be
 * pio0 — on RP2350B with our gpio_base=16 range, the helper
 * returns pio2. Use PIO_FUNCSEL_NUM so the GPIO mux actually
 * routes the pin to whichever PIO is running the program. */
static void __not_in_flash_func(lcd_pins_to_pio)(void)
{
        gpio_function_t fn = (gpio_function_t)PIO_FUNCSEL_NUM(lcd_pio, 0);
        /* Make sure SIO's last-state WR was 1 so the first `side 0`
         * PIO edge is a clean falling transition. */
        sio_hw->gpio_set = lcd_wr_mask;
        for (uint p = GPIO_LCD_D0; p <= LCD_DATA_LAST_PIN; p++) {
                gpio_set_function(p, fn);
        }
        gpio_set_function(GPIO_LCD_WR, fn);
}

static void __not_in_flash_func(lcd_pins_to_sio)(void)
{
        for (uint p = GPIO_LCD_D0; p <= LCD_DATA_LAST_PIN; p++) {
                gpio_set_function(p, GPIO_FUNC_SIO);
        }
        gpio_set_function(GPIO_LCD_WR, GPIO_FUNC_SIO);
        /* Restore the SIO-side idle state: WR high, data bus cleared. */
        sio_hw->gpio_set = lcd_wr_mask;
        lcd_set_data_bus(0);
}

#if !LCD_TEARFREE
/* Async double-buffered PIO+DMA frame push.
 *
 * Each call:
 *   1. Expand the framebuffer into the BACK staging buffer (~4 ms CPU
 *      work). This overlaps with the PREVIOUS frame's DMA still
 *      draining in the background.
 *   2. Wait for the previous DMA to finish (usually already done:
 *      12 ms DMA < 33 ms frame period), close that LDIMG, send DISP.
 *   3. Swap front/back, open a new LDIMG, kick DMA, return.
 *
 * Net core-1 blocking per frame: ~4 ms (stage_fill) + ~0 ms (DMA
 * already done) instead of the old ~16 ms synchronous path. */
static void __not_in_flash_func(lcd_write_full_frame_dma)(void)
{
        /* 1. Fill back buffer while prev DMA runs in background. */
        lcd_stage_fill(lcd_stage_back);
#if defined(VINTAGE_NOTEBOOK_RP2350B) && DISP_WIDTH == 800 && DISP_HEIGHT == 600 && !defined(UMAC_PB100)
        menubar_status_draw(lcd_stage_back, power_monitor_cell_shown(0), power_monitor_cell_shown(1), wifi_link_bars());
#endif

        /* 2. Close the previous frame if one is in flight. */
        if (lcd_frame_in_flight) {
                const uint32_t txstall = 1u << (PIO_FDEBUG_TXSTALL_LSB + lcd_pio_sm);
                dma_channel_wait_for_finish_blocking(lcd_dma_chan);
                while (!pio_sm_is_tx_fifo_empty(lcd_pio, lcd_pio_sm)) {
                        tight_loop_contents();
                }
                /* The last word is now in the OSR: up to 4 bytes (about 1.1 us at 15 MHz) still to go. Wait until
                 * the SM stalls on the empty FIFO again (WR high, last byte latched) instead of a fixed 1 us. */
                lcd_pio->fdebug = txstall;
                while (!(lcd_pio->fdebug & txstall)) {
                        tight_loop_contents();
                }
                lcd_pins_to_sio();
                lcd_finish_command();
                lcd_transfer_display_fast();
        }

        /* 3. Swap buffers and kick new DMA. */
        uint8_t *tmp = lcd_stage_front;
        lcd_stage_front = lcd_stage_back;
        lcd_stage_back = tmp;

        lcd_start_command(LCD_CMD_LDIMG);
        lcd_pins_to_pio();
        dma_channel_set_read_addr(lcd_dma_chan,
                                  (const uint32_t *)lcd_stage_front,
                                  false);
        /* 32-bit DMA reads from the uint8_t staging buffer:
         * LCD_TOTAL_BYTES / 4 transfers cover the whole frame. */
        dma_channel_set_trans_count(lcd_dma_chan,
                                    LCD_TOTAL_BYTES / 4u, true);
        lcd_frame_in_flight = true;
}

#endif

static void lcd_write_full_frame(void)
{
#if !LCD_TEARFREE
        if (lcd_pio_dma_ready) {
                lcd_write_full_frame_dma();
                return;
        }
#endif
        lcd_write_full_frame_sio();
}

static void lcd_pio_dma_init(void)
{
        /* RP2350 PIO can address GPIO 16..47 if gpio_base is set to 16.
         * The active LCD bus spans GPIO 21 (WR) and 23..30 (D0..D7).
         * Promote the gpio_base before any pio_* helper claims pins. */
        if (!pio_claim_free_sm_and_add_program_for_gpio_range(
                    &lcd_ls060_write_program, &lcd_pio, &lcd_pio_sm,
                    &lcd_pio_offset,
                    GPIO_LCD_WR,
                    (LCD_DATA_LAST_PIN - GPIO_LCD_WR) + 1, true)) {
                VIDEO_LOG("LCD PIO: could not claim state machine\n");
                return;
        }

        /* Claim the pins for PIO so the PIO's PINDIRS (the pad
         * output-enable for each pin) actually drives the physical
         * pads when we later write it. */
        for (uint p = GPIO_LCD_D0; p <= LCD_DATA_LAST_PIN; p++) {
                pio_gpio_init(lcd_pio, p);
        }
        pio_gpio_init(lcd_pio, GPIO_LCD_WR);
        /* NOTE: pio_sm_set_consecutive_pindirs() must run *after* the
         * state machine's clock is running. Calling it while the SM is
         * still disabled leaves the SET pindirs instruction queued in
         * the INSTR register, and any subsequent pio_sm_exec() (such
         * as the JMP inside pio_sm_init itself) overwrites it before
         * it ever executes — so the PIO output-enable bits stay zero
         * and the pads float. We do the pindirs call after
         * pio_sm_set_enabled below instead. */

        pio_sm_config c = lcd_ls060_write_program_get_default_config(lcd_pio_offset);
        sm_config_set_out_pins    (&c, GPIO_LCD_D0, LCD_DATA_PIN_COUNT);
        sm_config_set_sideset_pins(&c, GPIO_LCD_WR);
        /* SET_BASE=WR, SET_COUNT=1 so the program's one-shot
         * `set pindirs, 1` preamble writes the OE bit for WR. */
        sm_config_set_set_pins    (&c, GPIO_LCD_WR, 1);
        /* The PIO TX FIFO is 32-bit-wide. The 1-bpp staging buffer is a
         * tightly packed uint8_t[]; with shift_right autopull each 32-bit
         * FIFO word emits its low byte first, which matches the
         * little-endian memory layout (so panel pixels go out in
         * left-to-right order with no per-word swap). */
        sm_config_set_out_shift   (&c, true, true, 32);
        sm_config_set_fifo_join   (&c, PIO_FIFO_JOIN_TX);
        /* Program is 4 PIO cycles per byte write. At the 40 MHz default this
         * is ~100 ns/write, matching the panel high-speed 8-bit timing. */
        sm_config_set_clkdiv      (&c, (float)clock_get_hz(clk_sys) / LCD_PIO_TARGET_HZ);

        pio_sm_init(lcd_pio, lcd_pio_sm, lcd_pio_offset, &c);
        pio_sm_set_enabled(lcd_pio, lcd_pio_sm, true);
        /* The program's own preamble (MOV OSR,!NULL / OUT PINDIRS
         * / SET PINDIRS,1) sets the pad output-enable bits for
         * the active data pins and WR. It then falls through to the
         * main wrap loop which is what the DMA'd frames feed. */

        lcd_dma_chan = dma_claim_unused_channel(false);
        if (lcd_dma_chan < 0) {
                VIDEO_LOG("LCD PIO: could not claim DMA channel\n");
                pio_sm_set_enabled(lcd_pio, lcd_pio_sm, false);
                return;
        }

        dma_channel_config dc = dma_channel_get_default_config(lcd_dma_chan);
        /* 32-bit DMA transfers: each DMA word holds 4 panel bytes
         * (= 32 pixels in 1-bpp mode). Per-frame transfer count is
         * LCD_TOTAL_BYTES / 4. The staging buffers are 4-byte aligned. */
        channel_config_set_transfer_data_size(&dc, DMA_SIZE_32);
        channel_config_set_read_increment (&dc, true);
        channel_config_set_write_increment(&dc, false);
        channel_config_set_dreq(&dc, pio_get_dreq(lcd_pio, lcd_pio_sm, true));

        dma_channel_configure(lcd_dma_chan, &dc,
                              &lcd_pio->txf[lcd_pio_sm],  /* write addr */
                              NULL,                       /* read addr (set per frame) */
                              0,                          /* count (set per frame) */
                              false);

#if !LCD_TEARFREE
        lcd_stage_front = lcd_stage_a;
        lcd_stage_back = lcd_stage_b;
        lcd_frame_in_flight = false;
#endif
        lcd_pio_dma_ready = true;
        VIDEO_LOG("LCD PIO+DMA ready: pio_index=%u sm=%u offset=%u dma=%d "
                  "gpio_base=%u\n",
                  pio_get_index(lcd_pio), lcd_pio_sm, lcd_pio_offset,
                  lcd_dma_chan, pio_get_gpio_base(lcd_pio));

        /* Hand the pins back to SIO so the remaining init commands
         * (MOVIE arm, DISP, etc.) continue to bit-bang. The per-frame
         * lcd_pins_to_pio/_sio helpers re-mux around the DMA push. */
        lcd_pins_to_sio();
}

static void lcd_gpio_init(void)
{
#if LCD_WIDE_BUS_WIRED
        for (uint pin = GPIO_LCD_BUSSEL; pin <= LCD_DATA_LAST_PIN; pin++) {
                gpio_init(pin);
                gpio_set_dir(pin, GPIO_OUT);
        }

        for (uint pin = GPIO_LCD_D8; pin <= GPIO_LCD_D15; pin++) {
                gpio_init(pin);
                gpio_set_dir(pin, GPIO_IN);
                gpio_disable_pulls(pin);
        }
#else
        /* Notebook mainboard: BUSSEL, RD and D8-D15 are strapped on the lid adapter. Only RESET, CS, RS, WR
         * (GPIO18-21) and D0-D7 (GPIO23-30) are LCD pins; GPIO17 (LID_N) and GPIO22 (ESP CTS) stay untouched. */
        static const uint lcd_ctrl_pins[] = { GPIO_LCD_RESET, GPIO_LCD_CS, GPIO_LCD_RS, GPIO_LCD_WR };
        for (uint i = 0; i < sizeof(lcd_ctrl_pins) / sizeof(lcd_ctrl_pins[0]); i++) {
                gpio_init(lcd_ctrl_pins[i]);
                gpio_set_dir(lcd_ctrl_pins[i], GPIO_OUT);
        }
        for (uint pin = GPIO_LCD_D0; pin <= LCD_DATA_LAST_PIN; pin++) {
                gpio_init(pin);
                gpio_set_dir(pin, GPIO_OUT);
        }
        /* No series resistors on WR / D0-D7 (review 2026-12-02 X1) and about 66 mm of board + 100-150 mm hinge FFC +
         * 20 mm adapter to the panel: weakest drive and slow slew make the pad its own source termination and slow the
         * edges so WR (the latch strobe) does not ring through a second edge. At the 15 MHz PIO clock each phase is
         * 133 ns, far longer than the slowed edges. Scope WR at the adapter J1 at bring-up. */
        for (uint i = 0; i < sizeof(lcd_ctrl_pins) / sizeof(lcd_ctrl_pins[0]); i++) {
                gpio_set_drive_strength(lcd_ctrl_pins[i], GPIO_DRIVE_STRENGTH_2MA);
                gpio_set_slew_rate(lcd_ctrl_pins[i], GPIO_SLEW_RATE_SLOW);
        }
        for (uint pin = GPIO_LCD_D0; pin <= LCD_DATA_LAST_PIN; pin++) {
                gpio_set_drive_strength(pin, GPIO_DRIVE_STRENGTH_2MA);
                gpio_set_slew_rate(pin, GPIO_SLEW_RATE_SLOW);
        }
#endif

        gpio_init(GPIO_LCD_ACK);
        gpio_set_dir(GPIO_LCD_ACK, GPIO_IN);
        gpio_init(GPIO_LCD_OVSYNC);
        gpio_set_dir(GPIO_LCD_OVSYNC, GPIO_IN);

        gpio_init(GPIO_LCD_VDDL_EN);
        gpio_set_dir(GPIO_LCD_VDDL_EN, GPIO_OUT);

        lcd_set_data_bus(0);
#if LCD_WIDE_BUS_WIRED
        gpio_put(GPIO_LCD_BUSSEL, LCD_BUSSEL_LEVEL);
#endif
        gpio_put(GPIO_LCD_CS, 1);
        gpio_put(GPIO_LCD_RS, 0);
        gpio_put(GPIO_LCD_WR, 1);
#if LCD_WIDE_BUS_WIRED
        gpio_put(GPIO_LCD_RD, 1);
#endif
        gpio_put(GPIO_LCD_RESET, 0);
        gpio_put(GPIO_LCD_VDDL_EN, 0);
}

static void lcd_init_panel(void)
{
        debug_video_init_stage = 2;
        lcd_gpio_init();
        debug_video_init_stage = 0x30;

        debug_video_init_stage = 0x31;
        gpio_put(GPIO_LCD_VDDL_EN, 1);
        debug_video_init_stage = 0x32;
        debug_video_init_stage = 0x321;
        lcd_delay_ms(10);
        debug_video_init_stage = 0x33;
        debug_video_init_stage = 4;

        gpio_put(GPIO_LCD_RESET, 0);
        lcd_delay_ms(100);
        gpio_put(GPIO_LCD_RESET, 1);
        lcd_delay_ms(100);
        debug_video_init_stage = 5;

        lcd_log_status("LCD power-up");
        lcd_ovsync_edges = 0;
        lcd_use_movie_mode = false;
        debug_video_init_stage = 6;

        /* Required by the datasheet for 2.7V-3.3V operation before NORMAL. */
        lcd_write_u8(LCD_CMD_VOLTAGE_SETUP, 0x00u);
        lcd_write_params(LCD_CMD_NORMAL, NULL, 0);
        lcd_delay_ms(10);
        debug_video_init_stage = 7;

        /* Datasheet table 10-1: BUSSEL=L (8-bit bus) + PRTCLSEL=000 = 1
         * bit/pixel host protocol. No dither. */
        lcd_write_u8(LCD_CMD_DISPDIR, LCD_ROTATION_MODE);
        lcd_write_u8(LCD_CMD_PRTCLSEL, LCD_PROTOCOL_MODE);
        lcd_write_u8(LCD_CMD_DITHER, 0x00u);
        lcd_write_u8(LCD_CMD_MOVIE, 0x00u);
        lcd_write_u8(LCD_CMD_FLOAD, 0x00u);
        debug_video_init_stage = 8;

        /* Skip the manual black/white self-test on hardware. It uses the
         * slow bit-bang flood path and is currently the first reproducible
         * stop during panel bring-up. The real runtime path uses PIO+DMA
         * below, which is what we actually need for the Mac framebuffer. */
        debug_video_init_stage = 9;

        /* Arm the PIO+DMA pixel-push engine now that the panel protocol
         * regs are programmed and the self-test has already validated
         * the bit-bang path. If this init fails lcd_pio_dma_ready stays
         * false and `lcd_write_full_frame` falls back to SIO. */
        lcd_pio_dma_init();
        debug_video_init_stage = 10;

        /* Explicitly disable MOVIE and FLOAD so the panel only
         * latches RAM → pixels when we send an explicit DISP command
         * from `video_vsync` below. That gives us deterministic
         * wall-clock pacing (we target ~30 FPS) and full control over
         * when the latch happens relative to when DMA has finished
         * pushing the pixel data. */
        lcd_write_u8(LCD_CMD_MOVIE, 0x00u);
        lcd_write_u8(LCD_CMD_FLOAD, 0x00u);
        lcd_use_movie_mode = false;

        lcd_log_status("LCD ready");
        debug_video_init_stage = 11;
}

void video_init(uint32_t *framebuffer)
{
        static bool panel_inited = false;
        debug_video_init_stage = 1;
        video_framebuffer = framebuffer;
        if (!panel_inited) {
                lcd_init_panel();
                panel_inited = true;
        }
        debug_video_init_stage = 12;
}

#define LCD_GUEST_VSYNC_DIV  2u       /* Present every other guest vblank. */

#if LCD_TEARFREE
/* The panel is the clock. In movie mode it copies its memory to the glass by itself and pulses OVSYNC every 32.48 ms (measured
 * 2026-12-19, steady to 1 us). A copy takes 23.5 ms, a load 16 ms. The load starts 22 ms after the pulse and ends 5.5 ms after the
 * next one: whichever way the copy sits between two pulses, every line is written after it was shown and well before it is shown
 * again.
 * With the DISP command instead (used for the first pictures, and if OVSYNC is missing) the panel also refreshes by itself every
 * 0.91 s: that delays a DISP by up to 23 ms and can show a half loaded picture. */
#define LCD_LOAD_AT_US  22000u          /* after OVSYNC */
#define LCD_FRAME_US    33250u          /* DISP to DISP without OVSYNC */
#define LCD_FILL_US     14500u          /* DISP to the next load: the copy (24 ms) must stay ahead of the load (16 ms) */
volatile uint32_t debug_lcd_us[4];      /* last: fill time, OVSYNC to start of load, start to start, longest since cleared */
volatile uint32_t debug_lcd_movie;      /* 0 DISP, 1 movie mode, 2 no OVSYNC after LCD_SYNC_TRIES: DISP for good */
volatile uint32_t debug_lcd_sync_lost;  /* times OVSYNC went missing */
/* the first loss: time, now - last pulse (signed: negative = the pulse came after "now" was read), pulses, pulses handled, state,
 * pictures, OVSYNC pin, its interrupt enabled */
volatile uint32_t debug_lcd_loss[8];
#ifndef LCD_SYNC_OLD_ORDER
#define LCD_SYNC_OLD_ORDER 0            /* 1: read the clock first, as before 2026-12-19 (to reproduce the loss) */
#endif
#define LCD_SYNC_LOST_US 100000u        /* three pulses */
#define LCD_SYNC_TRIES  50u
static volatile uint32_t t_sync, n_sync;
static uint32_t sync_tries;

static void __not_in_flash_func(lcd_sync_irq)(void)
{
        if (gpio_get_irq_event_mask(GPIO_LCD_OVSYNC) & GPIO_IRQ_EDGE_RISE) {
                gpio_acknowledge_irq(GPIO_LCD_OVSYNC, GPIO_IRQ_EDGE_RISE);
                t_sync = time_us_32();
                n_sync++;
        }
}

static void __not_in_flash_func(lcd_load_start)(void)
{
        uint32_t t0 = time_us_32();

#if GREY
        if (grey_load())
                return;
#endif
        lcd_stage_fill(lcd_stage_a);
        debug_lcd_us[0] = time_us_32() - t0;
        lcd_start_command(LCD_CMD_LDIMG);
        lcd_pins_to_pio();
        dma_channel_set_read_addr(lcd_dma_chan, lcd_stage_a, false);
        dma_channel_set_trans_count(lcd_dma_chan, LCD_TOTAL_BYTES / 4u, true);
}

/* after the DMA: the last bytes are still on their way. Wait until the SM stalls (WR high, last byte latched). */
static void __not_in_flash_func(lcd_load_drain)(void)
{
        const uint32_t txstall = 1u << (PIO_FDEBUG_TXSTALL_LSB + lcd_pio_sm);

        while (!pio_sm_is_tx_fifo_empty(lcd_pio, lcd_pio_sm))
                tight_loop_contents();
        lcd_pio->fdebug = txstall;
        while (!(lcd_pio->fdebug & txstall))
                tight_loop_contents();
}

static enum { SHOWN, LOADING } st;
static uint32_t t_disp;

static void __not_in_flash_func(lcd_poll)(void)
{
        uint32_t since = time_us_32() - t_disp;

        if (st == SHOWN) {
                if (since >= LCD_FILL_US) {
                        lcd_load_start();
                        st = LOADING;
                }
                return;
        }
#if GREY
        if (grey_more())
                return;
#endif
        if (dma_channel_is_busy(lcd_dma_chan) || since < LCD_FRAME_US)
                return;
        lcd_load_drain();
        if (!gpio_get(GPIO_LCD_ACK) && since < 100000u) {       /* still copying (valid because CS is low) */
                debug_lcd_frames_skipped_busy++;
                return;
        }
        lcd_pins_to_sio();
        lcd_finish_command();
        lcd_transfer_display_fast();
        t_disp = time_us_32();
        st = SHOWN;
        debug_lcd_frames_sent++;
}

static void __not_in_flash_func(lcd_movie_poll)(void)
{
        static uint32_t done, t_load;
#if LCD_SYNC_OLD_ORDER
        uint32_t now0 = time_us_32();
#endif

        if (st == LOADING) {
#if GREY
                if (grey_more())
                        return;
#endif
                if (dma_channel_is_busy(lcd_dma_chan))
                        return;
                lcd_load_drain();
                lcd_pins_to_sio();
                lcd_finish_command();
                st = SHOWN;
                debug_lcd_frames_sent++;
                return;
        }
        uint32_t n = n_sync, t = t_sync;
#if LCD_SYNC_OLD_ORDER
        uint32_t now = now0;
#else
        uint32_t now = time_us_32();            /* after t: a pulse in between must not look like an old one */
#endif

        if (now - t > LCD_SYNC_LOST_US) {       /* the panel can miss the MOVIE command while it refreshes itself: again */
                if (!debug_lcd_sync_lost) {
                        debug_lcd_loss[0] = now;
                        debug_lcd_loss[1] = now - t;
                        debug_lcd_loss[2] = n;
                        debug_lcd_loss[3] = done;
                        debug_lcd_loss[4] = st;
                        debug_lcd_loss[5] = debug_lcd_frames_sent;
                        debug_lcd_loss[6] = gpio_get(GPIO_LCD_OVSYNC);
                        debug_lcd_loss[7] = (io_bank0_hw->proc0_irq_ctrl.inte[GPIO_LCD_OVSYNC / 8u] >> (4u * (GPIO_LCD_OVSYNC % 8u))) & 0xfu;
                }
                lcd_write_u8(LCD_CMD_MOVIE, 0x00u);
                debug_lcd_sync_lost++;
                debug_lcd_movie = ++sync_tries < LCD_SYNC_TRIES ? 0u : 2u;
                t_disp = now;
                return;
        }
        if (n != done)
                sync_tries = 0;
        if (n == done || now - t < LCD_LOAD_AT_US)
                return;
        done = n;
        if (now - t > LCD_LOAD_AT_US + 4000u) { /* core 0 was held up: leave the old picture rather than tear */
                debug_lcd_frames_skipped_busy++;
                return;
        }
        debug_lcd_us[1] = now - t;
        debug_lcd_us[2] = now - t_load;
        if (debug_lcd_us[2] > debug_lcd_us[3])
                debug_lcd_us[3] = debug_lcd_us[2];
        t_load = now;
        lcd_load_start();
        st = LOADING;
}

#if GREY
#include "grey_panel.inc"
#endif
/* Called all the time from the core-0 loop; before the Mac starts, from the splash, which wants its picture shown on return. */
void __not_in_flash_func(video_task)(void)
{
        if (video_pause_until_us) {
                if ((int32_t)(video_pause_until_us - time_us_32()) > 0)
                        return;
                video_pause_until_us = 0;
        }
        if (!lcd_pio_dma_ready)
                return;
#if GREY
        if (grey_switching())
                return;
#endif
        if (debug_lcd_movie == 1) {
                lcd_movie_poll();
        } else if (!debug_lcd_movie && st == SHOWN && debug_lcd_frames_sent >= 2u && time_us_32() - t_disp > 30000u) {
                static bool irq_added;

                if (!irq_added)
                        gpio_add_raw_irq_handler(GPIO_LCD_OVSYNC, lcd_sync_irq);
                irq_added = true;               /* a picture is in the panel: hand over */
                gpio_set_irq_enabled(GPIO_LCD_OVSYNC, GPIO_IRQ_EDGE_RISE, true);
                irq_set_enabled(IO_IRQ_BANK0, true);
                t_sync = time_us_32();
                debug_lcd_movie = 1;
                lcd_write_u8(LCD_CMD_MOVIE, 0x01u);
        } else if (debug_lcd_movie || st == LOADING || debug_lcd_frames_sent < 2u) {
                lcd_poll();
        }
}
#endif

void video_vsync(uint32_t mac_vsyncs)
{
#if LCD_TEARFREE
        if (lcd_pio_dma_ready) {
                uint32_t n = debug_lcd_frames_sent + 2u;        /* the load under way may hold the picture before */

                (void)mac_vsyncs;
                while ((int32_t)(debug_lcd_frames_sent - n) < 0 && !video_pause_until_us)
                        video_task();
                return;
        }
#endif
        static uint32_t frames_sent = 0;
        static uint32_t frames_skipped_busy = 0;
        static absolute_time_t last_status_log = 0;
        static uint32_t pending_guest_vsyncs = 0;
        absolute_time_t now;

        if (!mac_vsyncs) {
                return;
        }

        /* Boot-quiet gate: while video_pause_until_us is in the future,
         * skip the frame entirely. lcd_stage_fill (which reads PSRAM)
         * does not run, so the QMI is left to the 68k's RAM test. The
         * panel keeps showing whatever was last loaded (typically the
         * boot splash). */
        uint32_t pause_us = video_pause_until_us;
        if (pause_us) {
                uint32_t now_us = time_us_32();
                /* int32 subtraction handles the modular comparison
                 * correctly across the 32-bit wrap, as long as the
                 * pause window is < 35 minutes (always true in practice). */
                if ((int32_t)(pause_us - now_us) > 0) {
                        return;
                }
                /* Latch off the pause. Cheap and avoids reading the
                 * volatile every call after expiry. */
                video_pause_until_us = 0;
        }

        pending_guest_vsyncs += mac_vsyncs;
        if (pending_guest_vsyncs < LCD_GUEST_VSYNC_DIV) {
                return;
        }
        pending_guest_vsyncs %= LCD_GUEST_VSYNC_DIV;
        now = get_absolute_time();

        /* Panel must have finished its previous transfer before we
         * start pushing new data. ACK is low when busy. Skip the
         * frame entirely rather than stalling the emulator. Keep any
         * extra guest vblanks queued so the panel can catch the next
         * divided tick once it goes idle again. */
        if (!gpio_get(GPIO_LCD_ACK)) {
                frames_skipped_busy++;
                debug_lcd_frames_skipped_busy = frames_skipped_busy;
                debug_lcd_last_ack = 0;
                pending_guest_vsyncs += LCD_GUEST_VSYNC_DIV;
                return;
        }
        debug_lcd_last_ack = 1;

        /* Push the new frame. The double-buffered DMA path handles
         * LDIMG + data + DISP internally; for the SIO fallback we
         * still do LDIMG + data + DISP here. */
        lcd_write_full_frame();
        if (!lcd_pio_dma_ready) {
                lcd_transfer_display_fast();
        }
        frames_sent++;
        debug_lcd_frames_sent = frames_sent;

        if (video_runtime_diag &&
            absolute_time_diff_us(last_status_log, now) >= 5000 * 1000) {
                last_status_log = now;
                VIDEO_LOG("LCD frames=%" PRIu32 " skipped_busy=%" PRIu32 "\n",
                          frames_sent, frames_skipped_busy);
        }
}

void video_standby(void)
{
        /* Called from the core-0 loop between frame pushes (the pins are back on SIO then). */
#if LCD_TEARFREE
        for (uint32_t t0 = time_us_32(); lcd_pio_dma_ready && st == LOADING && time_us_32() - t0 < 100000u;)
                if (debug_lcd_movie == 1) lcd_movie_poll(); else lcd_poll();    /* finish the picture: the pins are on PIO until then */
        if (debug_lcd_movie == 1) {             /* other commands only while the panel is not copying: shortly before a pulse */
                uint32_t n = n_sync;

                for (uint32_t t0 = time_us_32(); n_sync == n && time_us_32() - t0 < 50000u;)
                        tight_loop_contents();
                lcd_delay_ms(30);
                lcd_write_u8(LCD_CMD_MOVIE, 0x00u);
        }
        lcd_delay_ms(35);                       /* let the last copy end */
#endif
        lcd_write_params(LCD_CMD_STBY, NULL, 0);
        lcd_delay_ms(70);                       /* tOFF1: 32 ms typ + one vertical period */
        gpio_put(GPIO_LCD_RESET, 0);
        lcd_delay_ms(1);
        gpio_put(GPIO_LCD_VDDL_EN, 0);
}
