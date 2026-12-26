/* Boot splash: animated "Booting..." screen with system config info,
 * drawn into the Mac framebuffer before the 68k starts. Rendered as
 * 1-bit-per-pixel (bit=1 means black). No dynamic allocation. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "boot_splash.h"

/* 6x8 bitmap font, column-major (bit 0 = top pixel). Covers the subset
 * of ASCII we use. Missing glyphs fall back to space. */
static const struct { char c; uint8_t cols[6]; } FONT[] = {
    { ' ', {0x00,0x00,0x00,0x00,0x00,0x00} },
    { '!', {0x00,0x00,0x4f,0x00,0x00,0x00} },
    { '.', {0x00,0x00,0x40,0x40,0x00,0x00} },
    { ',', {0x00,0x00,0x80,0x60,0x00,0x00} },
    { '-', {0x00,0x08,0x08,0x08,0x08,0x00} },
    { '+', {0x00,0x08,0x1c,0x08,0x00,0x00} },
    { '=', {0x00,0x14,0x14,0x14,0x14,0x00} },
    { ':', {0x00,0x00,0x24,0x00,0x00,0x00} },
    { ';', {0x00,0x40,0x34,0x00,0x00,0x00} },
    { '/', {0x00,0x60,0x18,0x06,0x00,0x00} },
    { '(', {0x00,0x00,0x3c,0x42,0x00,0x00} },
    { ')', {0x00,0x42,0x3c,0x00,0x00,0x00} },
    { '[', {0x00,0x00,0x7f,0x41,0x00,0x00} },
    { ']', {0x00,0x41,0x7f,0x00,0x00,0x00} },
    { '<', {0x00,0x08,0x14,0x22,0x00,0x00} },
    { '>', {0x00,0x22,0x14,0x08,0x00,0x00} },
    { '?', {0x02,0x01,0x51,0x09,0x06,0x00} },
    { '#', {0x14,0x7f,0x14,0x7f,0x14,0x00} },
    { '*', {0x14,0x08,0x3e,0x08,0x14,0x00} },
    { '\'',{0x00,0x00,0x07,0x00,0x00,0x00} },
    { '"', {0x00,0x07,0x00,0x07,0x00,0x00} },
    { '0', {0x3e,0x51,0x49,0x45,0x3e,0x00} },
    { '1', {0x00,0x42,0x7f,0x40,0x00,0x00} },
    { '2', {0x42,0x61,0x51,0x49,0x46,0x00} },
    { '3', {0x21,0x41,0x45,0x4b,0x31,0x00} },
    { '4', {0x18,0x14,0x12,0x7f,0x10,0x00} },
    { '5', {0x27,0x45,0x45,0x45,0x39,0x00} },
    { '6', {0x3c,0x4a,0x49,0x49,0x30,0x00} },
    { '7', {0x01,0x71,0x09,0x05,0x03,0x00} },
    { '8', {0x36,0x49,0x49,0x49,0x36,0x00} },
    { '9', {0x06,0x49,0x49,0x29,0x1e,0x00} },
    { 'A', {0x7e,0x11,0x11,0x11,0x7e,0x00} },
    { 'B', {0x7f,0x49,0x49,0x49,0x36,0x00} },
    { 'C', {0x3e,0x41,0x41,0x41,0x22,0x00} },
    { 'D', {0x7f,0x41,0x41,0x22,0x1c,0x00} },
    { 'E', {0x7f,0x49,0x49,0x49,0x41,0x00} },
    { 'F', {0x7f,0x09,0x09,0x09,0x01,0x00} },
    { 'G', {0x3e,0x41,0x49,0x49,0x7a,0x00} },
    { 'H', {0x7f,0x08,0x08,0x08,0x7f,0x00} },
    { 'I', {0x00,0x41,0x7f,0x41,0x00,0x00} },
    { 'J', {0x20,0x40,0x41,0x3f,0x01,0x00} },
    { 'K', {0x7f,0x08,0x14,0x22,0x41,0x00} },
    { 'L', {0x7f,0x40,0x40,0x40,0x40,0x00} },
    { 'M', {0x7f,0x02,0x0c,0x02,0x7f,0x00} },
    { 'N', {0x7f,0x04,0x08,0x10,0x7f,0x00} },
    { 'O', {0x3e,0x41,0x41,0x41,0x3e,0x00} },
    { 'P', {0x7f,0x09,0x09,0x09,0x06,0x00} },
    { 'Q', {0x3e,0x41,0x51,0x21,0x5e,0x00} },
    { 'R', {0x7f,0x09,0x19,0x29,0x46,0x00} },
    { 'S', {0x46,0x49,0x49,0x49,0x31,0x00} },
    { 'T', {0x01,0x01,0x7f,0x01,0x01,0x00} },
    { 'U', {0x3f,0x40,0x40,0x40,0x3f,0x00} },
    { 'V', {0x1f,0x20,0x40,0x20,0x1f,0x00} },
    { 'W', {0x3f,0x40,0x38,0x40,0x3f,0x00} },
    { 'X', {0x63,0x14,0x08,0x14,0x63,0x00} },
    { 'Y', {0x07,0x08,0x70,0x08,0x07,0x00} },
    { 'Z', {0x61,0x51,0x49,0x45,0x43,0x00} },
};

static const uint8_t *glyph_cols(char c)
{
    if (c >= 'a' && c <= 'z')
        c = (char)(c - 'a' + 'A');
    for (unsigned i = 0; i < sizeof(FONT) / sizeof(FONT[0]); i++) {
        if (FONT[i].c == c)
            return FONT[i].cols;
    }
    return FONT[0].cols;
}

static inline void set_pixel(uint8_t *fb, int stride, int x, int y,
                             int w, int h, int black)
{
    if (x < 0 || y < 0 || x >= w || y >= h)
        return;
    uint8_t *p = fb + y * stride + (x >> 3);
    uint8_t mask = (uint8_t)(0x80 >> (x & 7));
    if (black) *p |= mask;
    else       *p &= (uint8_t)~mask;
}

static void fill_rect(uint8_t *fb, int stride, int w, int h,
                      int x0, int y0, int rw, int rh, int black)
{
    for (int y = y0; y < y0 + rh; y++)
        for (int x = x0; x < x0 + rw; x++)
            set_pixel(fb, stride, x, y, w, h, black);
}

static int draw_char(uint8_t *fb, int stride, int w, int h,
                     int x, int y, char c, int scale)
{
    const uint8_t *cols = glyph_cols(c);
    for (int col = 0; col < 6; col++) {
        uint8_t bits = cols[col];
        for (int row = 0; row < 8; row++) {
            if ((bits >> row) & 1) {
                for (int sy = 0; sy < scale; sy++)
                    for (int sx = 0; sx < scale; sx++)
                        set_pixel(fb, stride,
                                  x + col * scale + sx,
                                  y + row * scale + sy,
                                  w, h, 1);
            }
        }
    }
    return x + 6 * scale;
}

static int text_width(const char *s, int scale)
{
    int n = 0;
    while (*s++) n++;
    return n * 6 * scale;
}

static int draw_text(uint8_t *fb, int stride, int w, int h,
                     int x, int y, const char *s, int scale)
{
    while (*s) x = draw_char(fb, stride, w, h, x, y, *s++, scale);
    return x;
}

static void draw_text_centered(uint8_t *fb, int stride, int w, int h,
                               int y, const char *s, int scale)
{
    int tw = text_width(s, scale);
    draw_text(fb, stride, w, h, (w - tw) / 2, y, s, scale);
}

static void format_bytes(char *out, size_t out_len, uint32_t n)
{
    if (n >= (1u << 20))
        snprintf(out, out_len, "%u.%u MB",
                 (unsigned)(n >> 20),
                 (unsigned)(((n & ((1u << 20) - 1)) * 10) >> 20));
    else if (n >= (1u << 10))
        snprintf(out, out_len, "%u KB", (unsigned)(n >> 10));
    else
        snprintf(out, out_len, "%u B", (unsigned)n);
}

void boot_splash_render(void *framebuffer, int width, int height,
                        const struct boot_splash_status *st)
{
    uint8_t *fb = (uint8_t *)framebuffer;
    int stride = width / 8;
    memset(fb, 0, (size_t)stride * height);

    int cx = width / 2;
    int cy = height / 2;

    /* Title (large) */
    draw_text_centered(fb, stride, width, height, cy - 160, "PICO MAC", 6);
    draw_text_centered(fb, stride, width, height, cy - 100,
#ifdef UMAC_PB100
                       "POWERBOOK 100, SYSTEM 7.1 ON RP2350", 2);
#else
                       "SYSTEM 7.0.1 ON RP2350", 2);
#endif

    /* System info block (left-aligned, centered as a group) */
    char line[64];
    char bytes_str[24];
    int block_x = cx - 180;
    int y = cy - 50 - (st->sd_state ? 12 : 0);  /* room for the card's lines */
    const int line_h = 22;
    const int scale = 2;

    format_bytes(bytes_str, sizeof(bytes_str), st->psram_bytes);
    snprintf(line, sizeof(line), "PSRAM:      %s", bytes_str);
    draw_text(fb, stride, width, height, block_x, y, line, scale);
    y += line_h;

    format_bytes(bytes_str, sizeof(bytes_str), st->flash_bytes);
    snprintf(line, sizeof(line), "FLASH:      %s", bytes_str);
    draw_text(fb, stride, width, height, block_x, y, line, scale);
    y += line_h;

    format_bytes(bytes_str, sizeof(bytes_str), st->disc_bytes);
    snprintf(line, sizeof(line), "DISC IMAGE: %s", bytes_str);
    draw_text(fb, stride, width, height, block_x, y, line, scale);
    y += line_h;

    format_bytes(bytes_str, sizeof(bytes_str), st->mac_ram_bytes);
    snprintf(line, sizeof(line), "MAC RAM:    %s", bytes_str);
    draw_text(fb, stride, width, height, block_x, y, line, scale);
    y += line_h;

    snprintf(line, sizeof(line), "USB HID:    %u MOUNTED",
             (unsigned)st->usb_hid_mounts);
    draw_text(fb, stride, width, height, block_x, y, line, scale);
    y += line_h;

    snprintf(line, sizeof(line), "USB DISC:   %s",
             st->usb_msc_present ? "PRESENT" : "NONE");
    draw_text(fb, stride, width, height, block_x, y, line, scale);
    y += line_h;

    /* The microSD card: is one in, can it be read, and which of its disk files the Mac gets (it has two drives for them). */
    if (st->sd_state) {
        if (st->sd_state == 1)
            snprintf(line, sizeof(line), st->elapsed_ms > 4000 ? "SD CARD:    SLOW TO ANSWER" : "SD CARD:    CHECKING");
        else if (st->sd_state == 2)
            snprintf(line, sizeof(line), "SD CARD:    NONE");
        else if (st->sd_state == 3)
            snprintf(line, sizeof(line), "SD CARD:    IN, NOT READABLE");
        else if (!st->sd_files)
            snprintf(line, sizeof(line), "SD CARD:    IN, NO DISK FILES");
        else if (st->sd_files > st->sd_used)
            snprintf(line, sizeof(line), "SD CARD:    %u DISK FILES, %u USED",
                     (unsigned)st->sd_files, (unsigned)st->sd_used);
        else
            snprintf(line, sizeof(line), "SD CARD:    %u DISK%s",
                     (unsigned)st->sd_files, st->sd_files == 1 ? "" : "S");
        draw_text(fb, stride, width, height, block_x, y, line, scale);
        y += line_h;
        for (unsigned i = 0; st->sd_state == 4 && i < st->sd_used && i < 2; i++) {
            snprintf(line, sizeof(line), "  %u: %.26s", i + 1, st->sd_name[i] ? st->sd_name[i] : "");
            draw_text(fb, stride, width, height, block_x, y, line, scale);
            y += line_h;
        }
    }

    /* Stage label, under the list however long that is */
    int label_y = y + 14 > cy + 100 ? y + 14 : cy + 100;
    if (st->stage_label) {
        draw_text_centered(fb, stride, width, height,
                           label_y, st->stage_label, 3);
    }

    /* Animated progress: spinning block of 5 dots with a rotating bright one */
    int dot_cy = label_y + 50;
    int dot_size = 16;
    int dot_gap  = 8;
    int ndots    = 5;
    int total_w  = ndots * dot_size + (ndots - 1) * dot_gap;
    int dot_x0   = cx - total_w / 2;
    uint32_t active = (st->frame_counter / 2) % (uint32_t)ndots;
    for (int i = 0; i < ndots; i++) {
        int x = dot_x0 + i * (dot_size + dot_gap);
        if ((uint32_t)i == active) {
            fill_rect(fb, stride, width, height,
                      x, dot_cy, dot_size, dot_size, 1);
        } else {
            /* Hollow outline */
            fill_rect(fb, stride, width, height, x, dot_cy, dot_size, 2, 1);
            fill_rect(fb, stride, width, height, x, dot_cy + dot_size - 2, dot_size, 2, 1);
            fill_rect(fb, stride, width, height, x, dot_cy, 2, dot_size, 1);
            fill_rect(fb, stride, width, height, x + dot_size - 2, dot_cy, 2, dot_size, 1);
        }
    }

    /* Elapsed time bottom-right */
    snprintf(line, sizeof(line), "T+%u.%us",
             (unsigned)(st->elapsed_ms / 1000),
             (unsigned)((st->elapsed_ms / 100) % 10));
    draw_text(fb, stride, width, height,
              width - text_width(line, 2) - 20,
              height - 40, line, 2);

    /* 2-pixel border */
    for (int t = 0; t < 2; t++) {
        fill_rect(fb, stride, width, height, t, t, width - 2 * t, 1, 1);
        fill_rect(fb, stride, width, height, t, height - 1 - t, width - 2 * t, 1, 1);
        fill_rect(fb, stride, width, height, t, t, 1, height - 2 * t, 1);
        fill_rect(fb, stride, width, height, width - 1 - t, t, 1, height - 2 * t, 1);
    }
}
