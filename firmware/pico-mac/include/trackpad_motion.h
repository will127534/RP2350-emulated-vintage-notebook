#ifndef TRACKPAD_MOTION_H
#define TRACKPAD_MOTION_H

/* The arithmetic of the trackpad driver, without hardware, so that it can be tested on a PC. */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "trackpad.h"

#define TP_REG_REPORT   0x000cu         /* previous cycle time ... absolute Y: 14 bytes */
#define TP_REPORT_LEN   14u

struct tp_report {
        uint8_t cycle_ms, gest0, gest1, info0, info1, fingers;
        int16_t rx, ry;
        uint16_t x, y;
};

#define TP_GEST0_TAP            0x01u
#define TP_INFO0_SHOW_RESET     0x80u
#define TP_INFO1_PALM           0x02u
#define TP_INFO1_TOO_MANY       0x04u

static inline void tp_parse(const uint8_t *b, struct tp_report *r)
{
        r->cycle_ms = b[0];
        r->gest0 = b[1];
        r->gest1 = b[2];
        r->info0 = b[3];
        r->info1 = b[4];
        r->fingers = b[5];
        r->rx = (int16_t)(uint16_t)(b[6] << 8 | b[7]);
        r->ry = (int16_t)(uint16_t)(b[8] << 8 | b[9]);
        r->x = (uint16_t)(b[10] << 8 | b[11]);
        r->y = (uint16_t)(b[12] << 8 | b[13]);
}

/* The module gives the full resolution between its first and last row of diamonds. Measured in Azoteq's AZC277A02
 * drawing, scaled on the 38 x 48 mm outline: columns (X, the 38 mm way) 7 x 4.37 mm, rows (Y, the 48 mm way) 7 x 5.61 mm.
 * So a count in X is shorter than one in Y, and both must be turned into mm before they are mixed. */
#define TP_SPAN_X_MM    30.6f
#define TP_SPAN_Y_MM    39.3f

struct tp_motion {
        float fx, fy;                   /* part of a pixel carried to the next report */
};

static inline void tp_move(struct tp_motion *m, const struct trackpad_tune *t, uint32_t res_x, uint32_t res_y,
                           int rx, int ry, uint32_t dt_us, int *dx, int *dy)
{
        float a = (float)rx * TP_SPAN_X_MM / (float)(res_x ? res_x : 1792u);
        float b = (float)ry * TP_SPAN_Y_MM / (float)(res_y ? res_y : 1792u);
        float sx = (t->orient & TRACKPAD_SWAP_XY) ? b : a;
        float sy = (t->orient & TRACKPAD_SWAP_XY) ? a : b;

        if (t->orient & TRACKPAD_INVERT_X)
                sx = -sx;
        if (t->orient & TRACKPAD_INVERT_Y)
                sy = -sy;
        if (dt_us < 5000u)
                dt_us = 5000u;
        if (dt_us > 40000u)
                dt_us = 40000u;

        float v = sqrtf(sx * sx + sy * sy) * 1e6f / (float)dt_us;       /* mm/s */
        float lo = (float)t->speed_slow, hi = (float)t->speed_fast;
        float k = hi > lo ? (v - lo) / (hi - lo) : 0.0f;
        if (k < 0.0f)
                k = 0.0f;
        if (k > 1.0f)
                k = 1.0f;
        float g = ((float)t->gain_slow + k * ((float)t->gain_fast - (float)t->gain_slow)) * 0.1f;

        m->fx += sx * g;
        m->fy += sy * g;
        *dx = (int)m->fx;               /* towards zero: the rest stays */
        *dy = (int)m->fy;
        m->fx -= (float)*dx;
        m->fy -= (float)*dy;
}

/* Click switch and taps -> one mouse button. */
#define TP_DEBOUNCE_US  6000u
#define TP_TAP_DOWN_US  50000u          /* three 60 Hz ticks: the Mac cannot miss it */
#define TP_TAP_GAP_US   40000u

struct tp_button {
        bool raw, click, down, click_in_touch;
        uint32_t t_raw, t_phase;
        uint8_t queue, phase;           /* phase: 0 idle, 1 down, 2 gap */
};

static inline bool tp_button_step(struct tp_button *b, bool raw, uint32_t now)     /* returns: click switch changed */
{
        bool changed = false;

        if (raw)
                b->click_in_touch = true;       /* a quick press is a tap to the module too: do not click twice */
        if (raw != b->raw) {
                b->raw = raw;
                b->t_raw = now;
        } else if (raw != b->click && now - b->t_raw >= TP_DEBOUNCE_US) {
                b->click = raw;
                changed = true;
                b->queue = 0;
        }
        if (b->phase == 1 && now - b->t_phase >= TP_TAP_DOWN_US) {
                b->phase = 2;
                b->t_phase = now;
        } else if (b->phase == 2 && now - b->t_phase >= TP_TAP_GAP_US) {
                b->phase = 0;
        }
        if (b->phase == 0 && b->queue) {
                b->queue--;
                b->phase = 1;
                b->t_phase = now;
        }
        b->down = b->click || b->phase == 1;
        return changed;
}

static inline void tp_button_touch(struct tp_button *b)         /* a finger has just come down */
{
        b->click_in_touch = b->raw || b->click;
}

static inline bool tp_button_tap(struct tp_button *b)
{
        if (b->click_in_touch || b->queue >= 2)
                return false;
        b->queue++;
        return true;
}

#endif
