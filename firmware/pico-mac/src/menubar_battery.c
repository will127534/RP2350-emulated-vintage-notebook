/* Wi-Fi and battery in the Mac's menu bar (notebook, Sharp panel).
 *
 * Runs on the finished staging frame just before it goes to the panel, so the Mac never sees it: no screen memory, cursor
 * or menu is changed, and it vanishes by itself when an application hides the menu bar.
 *
 * Left to right: four signal bars (solid = signal, all hollow with a cross = not connected), then for each cell seen a
 * battery symbol filled by its voltage and the voltage itself, left bay first. No cell seen: the bars alone.
 *
 * 2026-12-22: the Wi-Fi bars and the battery symbols are new. The reading used to end at x = 727, where SuperClock
 * now shows the time, so it hid itself (it stays away from anything wider than the pointer); it ends at x = 639 now.
 */
#include "menubar_battery.h"

#include <stdbool.h>
#include <string.h>

#ifdef PICO
#include "pico.h"
#else
#define __not_in_flash_func(f)  f
#endif

#define STRIDE          100u
#define BAR_LINE        19u             /* the black line under the 20-line menu bar */
#define TEXT_Y          5u              /* cap height of the menu titles: lines 5 to 13 */
#define TEXT_H          9u
#ifdef UMAC_PB100
#define BOX_BYTE        56u             /* PowerBook build, System 7.1: box x = 448 .. 591. SuperClock shows a battery mark too
                                         * there, so its time starts at about 614 (606 with a two-digit hour) */
#else
#define BOX_BYTE        62u             /* box x = 496 .. 639; SuperClock's time starts at about 652, the help icon at 740 */
#endif
#define BOX_BYTES       18u
#define BOX_BITS        (BOX_BYTES * 8u)
#define CLEAR_LEFT      24u             /* keep this far from the last menu title */
#define CURSOR_W        16u

struct glyph { char c; uint8_t w, row[TEXT_H]; };       /* row: MSB = left pixel; w includes the gap */
static const struct glyph font[] = {
        { '0', 7, { 0x78, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0x78 } },
        { '1', 7, { 0x30, 0x70, 0xf0, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30 } },
        { '2', 7, { 0x78, 0xcc, 0x0c, 0x0c, 0x18, 0x30, 0x60, 0xc0, 0xfc } },
        { '3', 7, { 0x78, 0xcc, 0x0c, 0x0c, 0x38, 0x0c, 0x0c, 0xcc, 0x78 } },
        { '4', 7, { 0x18, 0x38, 0x38, 0x58, 0x58, 0x98, 0xfc, 0x18, 0x18 } },
        { '5', 7, { 0xfc, 0xc0, 0xc0, 0xf8, 0x0c, 0x0c, 0x0c, 0xcc, 0x78 } },
        { '6', 7, { 0x38, 0x60, 0xc0, 0xf8, 0xcc, 0xcc, 0xcc, 0xcc, 0x78 } },
        { '7', 7, { 0xfc, 0x0c, 0x0c, 0x18, 0x18, 0x30, 0x30, 0x30, 0x30 } },
        { '8', 7, { 0x78, 0xcc, 0xcc, 0xcc, 0x78, 0xcc, 0xcc, 0xcc, 0x78 } },
        { '9', 7, { 0x78, 0xcc, 0xcc, 0xcc, 0xcc, 0x7c, 0x0c, 0x18, 0x70 } },
        { '.', 3, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0xc0 } },
        { 'V', 7, { 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0x78, 0x78, 0x30 } },
        { ' ', 4, { 0 } },
};

static uint8_t text[TEXT_H][BOX_BYTES]; /* 1 = black */
static uint32_t text_x;                 /* first used column of the box */

static const struct glyph *find(char c)
{
        for (unsigned int i = 0; i < sizeof(font) / sizeof(font[0]); i++)
                if (font[i].c == c)
                        return &font[i];
        return &font[sizeof(font) / sizeof(font[0]) - 1u];
}

static char *volts(char *p, uint32_t v)
{
        *p++ = (char)('0' + v / 100u % 10u);
        *p++ = '.';
        *p++ = (char)('0' + v / 10u % 10u);
        *p++ = (char)('0' + v % 10u);
        *p++ = 'V';
        return p;
}

static void dot(unsigned int x, unsigned int y)
{
        if (x < BOX_BITS && y < TEXT_H)
                text[y][x / 8u] |= (uint8_t)(0x80u >> (x & 7u));
}

/* Four bars of 3 x 3, 5, 7, 9 standing on the bottom line; the first `bars` solid, the rest outlines. Not connected: all
 * outlines and a small cross after them. Returns the width. */
static unsigned int wifi_sign(unsigned int x, int bars, bool draw)
{
        if (draw) {
                for (unsigned int b = 0; b < 4u; b++) {
                        unsigned int h = 3u + 2u * b, top = TEXT_H - h;

                        for (unsigned int y = top; y < TEXT_H; y++)
                                for (unsigned int k = 0; k < 3u; k++)
                                        if ((int)b < bars || k != 1u || y == top || y == TEXT_H - 1u)
                                                dot(x + 4u * b + k, y);
                }
                if (!bars)
                        for (unsigned int k = 0; k < 5u; k++) {
                                dot(x + 17u + k, 2u + k);
                                dot(x + 17u + k, 6u - k);
                        }
        }
        return bars ? 15u : 22u;
}

/* A cell: 16 x 9 outline with a contact on the right, filled in four steps, then the voltage. v in 10 mV. */
static unsigned int cell(unsigned int x, uint32_t v, bool draw)
{
        char s[8], *e = volts(s, v);
        unsigned int level = v >= 400u ? 4u : v >= 385u ? 3u : v >= 372u ? 2u : v >= 360u ? 1u : 0u, w = 18u + 3u;

        *e = 0;
        if (draw) {
                for (unsigned int k = 0; k < 16u; k++) {
                        dot(x + k, 0);
                        dot(x + k, TEXT_H - 1u);
                }
                for (unsigned int y = 1; y < TEXT_H - 1u; y++) {
                        dot(x, y);
                        dot(x + 15u, y);
                }
                for (unsigned int y = 3; y < 6u; y++) {
                        dot(x + 16u, y);
                        dot(x + 17u, y);
                }
                for (unsigned int k = 0; k < 3u * level; k++)
                        for (unsigned int y = 2; y < TEXT_H - 2u; y++)
                                dot(x + 2u + k, y);
        }
        for (const char *p = s; *p; p++) {
                const struct glyph *g = find(*p);

                if (draw)
                        for (unsigned int y = 0; y < TEXT_H; y++)
                                for (unsigned int k = 0; k < g->w; k++)
                                        if (g->row[y] & (0x80u >> k))
                                                dot(x + w + k, y);
                w += g->w;
        }
        return w - 1u;                  /* without the last glyph's gap */
}

static unsigned int layout(unsigned int x, uint32_t left, uint32_t right, int wifi, bool draw)
{
        unsigned int x0 = x;

        if (wifi >= 0)
                x += wifi_sign(x, wifi, draw);
        for (int i = 0; i < 2; i++) {
                uint32_t v = i ? right : left;

                if (!v)
                        continue;
                if (x != x0)
                        x += 8u;
                x += cell(x, v, draw);
        }
        return x - x0;
}

static void render(uint32_t left, uint32_t right, int wifi)
{
        memset(text, 0, sizeof(text));
        text_x = BOX_BITS - layout(0, left, right, wifi, false);
        layout(text_x, left, right, wifi, true);
}

void __not_in_flash_func(menubar_status_draw)(uint8_t *frame, uint32_t left, uint32_t right, int wifi)
{
        static uint32_t drawn_left, drawn_right;
        static int drawn_wifi = -2;
        uint8_t under[TEXT_H + 2u][BOX_BYTES];  /* what the Mac shows there, 1 = black, one line more above and below */
        unsigned int white = 0, lo = BOX_BITS, hi = 0;

        if (wifi > 4)
                wifi = 4;
        if (!left && !right && wifi < 0)
                return;
        if (left != drawn_left || right != drawn_right || wifi != drawn_wifi) {
                render(left, right, wifi);
                drawn_left = left;
                drawn_right = right;
                drawn_wifi = wifi;
        }

        /* A menu bar is on screen when line 19 is black right across; the mouse pointer may hide a few pixels of it. */
        for (unsigned int i = 0; i < STRIDE; i++)
                for (uint8_t v = frame[BAR_LINE * STRIDE + i]; v; v &= (uint8_t)(v - 1u))
                        white++;
        if (white > CURSOR_W)
                return;

        /* The place must be free.  Something no wider than a pointer is the pointer; anything wider is a menu title, an open
         * menu or a flashing bar, and then the reading stays away. */
        unsigned int first = (text_x - CLEAR_LEFT) / 8u;
        for (unsigned int i = first; i < BOX_BYTES; i++) {
                uint8_t v = 0;
                for (unsigned int y = 1; y < BAR_LINE; y++)
                        v |= (uint8_t)~frame[y * STRIDE + BOX_BYTE + i];
                if (!v)
                        continue;
                for (unsigned int k = 0; k < 8u; k++)
                        if (v & (0x80u >> k)) {
                                if (i * 8u + k < lo)
                                        lo = i * 8u + k;
                                hi = i * 8u + k;
                        }
        }
        if (lo <= hi && hi - lo >= CURSOR_W)
                return;

        for (unsigned int y = 0; y < TEXT_H + 2u; y++)
                for (unsigned int i = 0; i < BOX_BYTES; i++)
                        under[y][i] = (uint8_t)~frame[(TEXT_Y - 1u + y) * STRIDE + BOX_BYTE + i];

        /* The pointer stays in front, with its usual one-pixel white edge. */
        for (unsigned int y = 0; y < TEXT_H; y++) {
                uint8_t *d = frame + (TEXT_Y + y) * STRIDE + BOX_BYTE;
                unsigned int prev = 0, cur = under[y][0] | under[y + 1u][0] | under[y + 2u][0];
                for (unsigned int i = 0; i < BOX_BYTES; i++) {
                        unsigned int nxt = i + 1u < BOX_BYTES ? under[y][i + 1u] | under[y + 1u][i + 1u] | under[y + 2u][i + 1u] : 0;
                        unsigned int edge = cur | cur << 1 | cur >> 1 | prev << 7 | nxt >> 7;
                        d[i] &= (uint8_t)~(text[y][i] & ~edge);
                        prev = cur;
                        cur = nxt;
                }
        }
}
