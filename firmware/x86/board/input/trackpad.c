/* Trackpad of the notebook: Azoteq TPS48-P203-S (IQS572 with the standard B000 I2C firmware) and the click switch.
 *
 * Register facts: Azoteq IQS5xx-B000 datasheet rev 2.1 (mechanical/reference), tables 8.1 and 8.10, sections 5-8.
 * Wiring (netlist, J7): I2C0 (GPIO4 / 5, 10 k pull-ups, shared with the codec 0x18 and the RTC 0x52), RDY on GPIO44
 * (active high, 10 k pull-up), click switch to GND on GPIO45 (pull-up), no reset line.
 *
 * The module raises RDY when it has something to report and holds its data until the host writes to 0xEEEE. Event mode is
 * on, so nothing happens on the bus while nobody touches the pad.
 *
 * Nothing here waits. Every transfer fits the 16-entry FIFO of the I2C block: one poll fills it, a later poll collects
 * the result. All users of I2C0 run on core 0 once core 1 has set up the codec; trackpad_poll() is not called before that.
 * With RDY pulled up, a missing module looks like "ready" and then does not answer; the driver then backs off.
 */
#include "trackpad.h"

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/structs/io_bank0.h"

#include "hid.h"
#include "hw.h"
#include "trackpad_motion.h"

#define TP_I2C                  i2c0
#define TP_ADDR                 0x74u
#define TP_BAUD                 100000u         /* as src/audio.c; all parts on the bus and the 10 k pull-ups allow it */
#define PIN_SDA                 PICO_DEFAULT_I2C_SDA_PIN
#define PIN_SCL                 PICO_DEFAULT_I2C_SCL_PIN

#define XFER_TIMEOUT_US         30000u          /* RDY is up: an answer takes 1.5 ms, or one sensing cycle of stretching */
#define FORCED_TIMEOUT_US       300000u         /* RDY is down: the module stretches the clock until its next cycle */
#define RDY_WAIT_US             400000u         /* set-up: wait this long for RDY before asking unasked */
#define RDY_STALE_US            25000u          /* RDY high, no new edge seen since the last report: ask anyway */
#define RETRY_FIRST_US          500000u
#define RETRY_MAX_US            4000000u
#define MAX_ERRORS              4u              /* in a row, then start again from the beginning */
#define CLICK_FREEZE_US         50000u          /* pressing or letting go rolls the finger: hold the pointer still */

/* How the module lies in the case (interfaces.md, 2026-12-01): sensing face up, solder pads toward the keyboard, so the
 * notch edge is on the right. Seen from above with the notch up, Rx0 (X = 0) is the left column and Tx0 (Y = 0) the row at
 * the notch (traced in Azoteq's bottom assembly drawing, which is seen from the back). Turned a quarter to the right, the
 * module's +X points to the user (screen down) and its +Y to the left. This takes the stored electrode order to be Rx0..7,
 * Tx0..7. Wrong way round on the real pad: change this line, or trackpad_tune.orient with a debugger to try. */
#define TRACKPAD_ORIENT         (TRACKPAD_SWAP_XY | TRACKPAD_INVERT_X)

#define REG_PRODUCT             0x0000u
#define REG_SYS_CONTROL0        0x0431u         /* bit 7 acknowledge reset */
#define REG_SYS_CONFIG0         0x058eu         /* bit 6 set-up complete */
#define REG_SYS_CONFIG1         0x058fu
#define REG_XY_CONFIG0          0x0669u         /* bits 2-0 swap axes, flip Y, flip X */
#define REG_GESTURES1           0x06b7u         /* bit 0 single tap */
#define REG_END                 0xeeeeu

#define CFG1_EVENT_MODE         0x01u
#define CFG1_GESTURE_EVENT      0x02u
#define CFG1_TP_EVENT           0x04u

enum { ST_OFF, ST_WAIT_SETUP, ST_SETUP, ST_WAIT_RDY, ST_REPORT, ST_SEND_END, ST_END };

volatile struct trackpad_status trackpad_status;
volatile struct trackpad_tune trackpad_tune = {
        .orient = TRACKPAD_ORIENT,
        .gain_slow = 70,
        .gain_fast = 200,
        .speed_slow = 25,
        .speed_fast = 220,
        .tap_click = 1,
};

#define TPS trackpad_status

static struct { bool busy; uint8_t rlen; uint32_t t0, limit; } xfer;
static uint8_t rx_buf[16];
static uint32_t state_t, retry_us = RETRY_FIRST_US, errors_in_a_row, last_report_t;
static uint8_t setup_step, nack_retry, cfg0;
static bool started, said_missing, forced;
static uint32_t prev_fingers, freeze_t;
static bool freeze;
static struct tp_button btn;
static struct tp_motion motion;

static void go(uint32_t st)
{
        TPS.state = st;
        state_t = time_us_32();
}

/* ---- I2C without waiting ---- */

static void bus_reset(void);
static void failed(void);

static bool xfer_start(uint16_t reg, const uint8_t *w, uint wlen, uint rlen, uint32_t limit)   /* false: not yet, call again */
{
        i2c_hw_t *hw = i2c_get_hw(TP_I2C);
        static uint32_t blocked_t;
        static bool blocked;

        if (hw->status & I2C_IC_STATUS_ACTIVITY_BITS) {         /* usual for a moment after a stop */
                if (!blocked) {
                        blocked = true;
                        blocked_t = time_us_32();
                } else if (time_us_32() - blocked_t > XFER_TIMEOUT_US) {
                        blocked = false;
                        TPS.last_error = 3;
                        bus_reset();
                        failed();
                }
                return false;
        }
        blocked = false;
        hw->enable = 0;
        hw->tar = TP_ADDR;
        hw->enable = 1;
        (void)hw->clr_intr;
        (void)hw->clr_tx_abrt;
        (void)hw->clr_stop_det;
        while (hw->rxflr)
                (void)hw->data_cmd;
        hw->data_cmd = reg >> 8;
        hw->data_cmd = (reg & 0xffu) | (wlen || rlen ? 0u : I2C_IC_DATA_CMD_STOP_BITS);
        for (uint i = 0; i < wlen; i++)
                hw->data_cmd = w[i] | (i == wlen - 1u ? I2C_IC_DATA_CMD_STOP_BITS : 0u);
        for (uint i = 0; i < rlen; i++)
                hw->data_cmd = I2C_IC_DATA_CMD_CMD_BITS | (i ? 0u : I2C_IC_DATA_CMD_RESTART_BITS) |
                               (i == rlen - 1u ? I2C_IC_DATA_CMD_STOP_BITS : 0u);
        xfer.busy = true;
        xfer.rlen = (uint8_t)rlen;
        xfer.t0 = time_us_32();
        xfer.limit = limit;
        return true;
}

/* A fresh start for the I2C block, and nine clocks if a slave was left holding SDA: about 0.1 ms. */
static void bus_reset(void)
{
        xfer.busy = false;
        i2c_deinit(TP_I2C);
        if (gpio_get(PIN_SCL) && !gpio_get(PIN_SDA)) {
                gpio_put(PIN_SCL, 0);
                gpio_set_dir(PIN_SCL, GPIO_IN);
                gpio_set_function(PIN_SCL, GPIO_FUNC_SIO);
                for (int i = 0; i < 9 && !gpio_get(PIN_SDA); i++) {
                        gpio_set_dir(PIN_SCL, GPIO_OUT);
                        busy_wait_us_32(5);
                        gpio_set_dir(PIN_SCL, GPIO_IN);
                        busy_wait_us_32(5);
                }
                gpio_set_function(PIN_SCL, GPIO_FUNC_I2C);
        }
        i2c_init(TP_I2C, TP_BAUD);
}

enum { X_BUSY, X_OK, X_NACK, X_FAIL };

static int xfer_poll(void)
{
        i2c_hw_t *hw = i2c_get_hw(TP_I2C);

        if (!(hw->raw_intr_stat & I2C_IC_RAW_INTR_STAT_STOP_DET_BITS)) {
                if (time_us_32() - xfer.t0 < xfer.limit)
                        return X_BUSY;
                TPS.last_error = 2;
                bus_reset();
                return X_FAIL;
        }
        xfer.busy = false;
        uint32_t why = hw->tx_abrt_source & 0x1ffffu;
        (void)hw->clr_stop_det;
        if (why) {
                (void)hw->clr_tx_abrt;
                TPS.last_error = why << 16 | 1u;
                return X_NACK;
        }
        if (hw->rxflr < xfer.rlen) {
                TPS.last_error = 4;
                return X_FAIL;
        }
        for (uint i = 0; i < xfer.rlen; i++)
                rx_buf[i] = (uint8_t)hw->data_cmd;
        return X_OK;
}

bool trackpad_bus_busy(void)
{
        return xfer.busy;
}

void trackpad_bus_claim(void)
{
        if (!xfer.busy)
                return;
        uint32_t t = time_us_32();
        while (!(i2c_get_hw(TP_I2C)->raw_intr_stat & I2C_IC_RAW_INTR_STAT_STOP_DET_BITS))
                if (time_us_32() - t > 2000u)
                        break;
        /* whatever was read is given up: the report is asked for again */
        bus_reset();
        if (TPS.state == ST_SETUP)
                go(ST_WAIT_SETUP);
        else if (TPS.state == ST_REPORT || TPS.state == ST_END)
                go(ST_WAIT_RDY);
}

/* ---- RDY: the pad latches a rising edge whether or not an interrupt is enabled ---- */

static bool rdy_edge(void)
{
        return (io_bank0_hw->intr[GPIO_TP_INT / 8u] >> (4u * (GPIO_TP_INT % 8u))) & GPIO_IRQ_EDGE_RISE;
}

static void rdy_edge_clear(void)
{
        gpio_acknowledge_irq(GPIO_TP_INT, GPIO_IRQ_EDGE_RISE);
}

/* ---- set-up, one transfer per step ---- */

static void failed(void)
{
        TPS.errors++;
        if (TPS.present && ++errors_in_a_row < MAX_ERRORS) {
                go(ST_WAIT_RDY);
                return;
        }
        if (!said_missing) {
                said_missing = true;
                printf("Trackpad: %s (error 0x%x), trying again quietly\n", TPS.present ? "stopped answering" : "no answer at I2C 0x74",
                       (unsigned int)TPS.last_error);
        }
        TPS.present = 0;
        TPS.fingers = 0;
        prev_fingers = 0;
        errors_in_a_row = 0;
        go(ST_OFF);
}

static bool setup_send(void)
{
        uint32_t limit = forced ? FORCED_TIMEOUT_US : XFER_TIMEOUT_US;
        uint8_t v;

        switch (setup_step) {
        case 0: return xfer_start(REG_PRODUCT, NULL, 0, 6, limit);
        case 1: return xfer_start(REG_XY_CONFIG0, NULL, 0, 9, limit);
        case 2: return xfer_start(REG_SYS_CONFIG0, NULL, 0, 2, limit);
        case 3: v = (uint8_t)(TPS.xy_config & ~7u);             /* plain axes; the turn is done in tp_move() */
                return xfer_start(REG_XY_CONFIG0, &v, 1, 0, limit);
        case 4: { static const uint8_t g[2] = { TP_GEST0_TAP, 0 };      /* tap only; no two-finger gestures */
                return xfer_start(REG_GESTURES1, g, 2, 0, limit); }
        case 5: { uint8_t c[2] = { (uint8_t)(cfg0 | 0x40u), CFG1_EVENT_MODE | CFG1_GESTURE_EVENT | CFG1_TP_EVENT };
                return xfer_start(REG_SYS_CONFIG0, c, 2, 0, limit); }
        case 6: v = 0x80u;
                return xfer_start(REG_SYS_CONTROL0, &v, 1, 0, limit);
        default: v = 1;
                rdy_edge_clear();
                return xfer_start(REG_END, &v, 1, 0, limit);
        }
}

static bool setup_take(void)            /* false: not our module */
{
        switch (setup_step) {
        case 0:
                TPS.product = (uint32_t)rx_buf[0] << 8 | rx_buf[1];
                TPS.project = (uint32_t)rx_buf[2] << 8 | rx_buf[3];
                TPS.version = (uint32_t)rx_buf[4] << 8 | rx_buf[5];
                if (TPS.product != 58u && TPS.product != 40u && TPS.product != 52u) {
                        TPS.last_error = 5;
                        return false;
                }
                break;
        case 1:
                /* after a restart of the module this is its stored value again, so this is always the original */
                if (!TPS.present || (rx_buf[0] & 7u))
                        TPS.xy_config = rx_buf[0];
                TPS.res_x = (uint32_t)rx_buf[5] << 8 | rx_buf[6];
                TPS.res_y = (uint32_t)rx_buf[7] << 8 | rx_buf[8];
                break;
        case 2:
                cfg0 = rx_buf[0];
                break;
        }
        return true;
}

static void setup_poll(uint32_t now)
{
        if (!xfer.busy) {
                if (nack_retry && now - state_t < 200u)         /* a sleeping module wants 150 us after its first NACK */
                        return;
                (void)setup_send();
                return;
        }
        int r = xfer_poll();
        if (r == X_BUSY)
                return;
        if (r == X_NACK && nack_retry < 3) {
                nack_retry++;
                state_t = now;
                return;
        }
        if (r != X_OK || !setup_take()) {
                failed();
                return;
        }
        nack_retry = 0;
        forced = false;                 /* the window stays open until REG_END */
        state_t = now;
        if (setup_step++ < 7)
                return;
        TPS.present = 1;
        TPS.resets_seen++;
        errors_in_a_row = 0;
        retry_us = RETRY_FIRST_US;
        if (TPS.resets_seen == 1 || said_missing)
                printf("Trackpad: IQS5xx product %u project %u firmware %u.%u, %ux%u, axes 0x%02x\n", (unsigned int)TPS.product,
                       (unsigned int)TPS.project, (unsigned int)(TPS.version >> 8), (unsigned int)(TPS.version & 0xffu),
                       (unsigned int)TPS.res_x, (unsigned int)TPS.res_y, (unsigned int)TPS.xy_config);
        said_missing = false;
        go(ST_WAIT_RDY);
}

static void start_setup(void)
{
        setup_step = 0;
        nack_retry = 0;
        go(ST_SETUP);
}

/* ---- reports ---- */

static bool take_report(uint32_t now)   /* true: the module has restarted and lost its settings */
{
        struct tp_report r;
        struct trackpad_tune tune = trackpad_tune;
        int dx, dy;

        tp_parse(rx_buf, &r);
        TPS.reports++;
        TPS.info = (uint32_t)r.info0 << 8 | r.info1;
        TPS.fingers = r.fingers;
        TPS.rel_x = r.rx;
        TPS.rel_y = r.ry;
        if (r.fingers) {
                TPS.x = r.x;
                TPS.y = r.y;
        }
        if (r.info0 & TP_INFO0_SHOW_RESET)
                return true;

        if (r.fingers && !prev_fingers) {
                tp_button_touch(&btn);
                motion.fx = motion.fy = 0.0f;
        }
        if ((r.gest0 & TP_GEST0_TAP) && tune.tap_click && tp_button_tap(&btn))
                TPS.taps++;

        /* One finger only. The first report after a second finger has gone can carry the jump between the two. */
        if (r.fingers == 1 && prev_fingers == 1 && !(r.info1 & (TP_INFO1_PALM | TP_INFO1_TOO_MANY)) && !freeze) {
                tp_move(&motion, &tune, TPS.res_x, TPS.res_y, r.rx, r.ry, now - last_report_t, &dx, &dy);
                if (dx || dy)
                        hid_mouse_inject_move(dx, dy);
        }
        prev_fingers = r.fingers;
        last_report_t = now;
        return false;
}

static void poll_button(uint32_t now)
{
        bool was = btn.raw;

        (void)tp_button_step(&btn, !gpio_get(GPIO_TP_CLICK_N), now);
        if (btn.raw != was) {
                freeze = true;
                freeze_t = now;
        }
        if (freeze && now - freeze_t > CLICK_FREEZE_US)
                freeze = false;
        TPS.click = btn.click;
        if (TPS.button != (uint32_t)btn.down) {
                TPS.button = btn.down;
                hid_mouse_set_pad_button(btn.down);
        }
}

void trackpad_poll(void)
{
        uint32_t now = time_us_32();
        static const uint8_t any = 1;
        int r;

        if (!started) {                 /* pins: io_init() in main.c */
                started = true;
                go(ST_WAIT_SETUP);
        }
        poll_button(now);

        switch (TPS.state) {
        case ST_OFF:
                if (now - state_t < retry_us)
                        return;
                retry_us = retry_us * 2u > RETRY_MAX_US ? RETRY_MAX_US : retry_us * 2u;
                if (!gpio_get(PIN_SCL) || !gpio_get(PIN_SDA)) {
                        bus_reset();
                        if (!gpio_get(PIN_SCL) || !gpio_get(PIN_SDA)) {
                                TPS.last_error = 3;
                                failed();
                                return;
                        }
                }
                go(ST_WAIT_SETUP);
                return;

        case ST_WAIT_SETUP:
                forced = !gpio_get(GPIO_TP_INT);
                if (!forced || now - state_t > RDY_WAIT_US)
                        start_setup();
                return;

        case ST_SETUP:
                setup_poll(now);
                return;

        case ST_WAIT_RDY:
                if (!gpio_get(GPIO_TP_INT) || (!rdy_edge() && now - state_t < RDY_STALE_US))
                        return;
                if (xfer_start(TP_REG_REPORT, NULL, 0, TP_REPORT_LEN, XFER_TIMEOUT_US))
                        go(ST_REPORT);
                return;

        case ST_REPORT:
                r = xfer_poll();
                if (r == X_BUSY)
                        return;
                if (r != X_OK) {
                        failed();
                        return;
                }
                errors_in_a_row = 0;
                if (take_report(now)) {
                        forced = false;
                        prev_fingers = 0;
                        start_setup();
                        return;
                }
                go(ST_SEND_END);
                return;

        case ST_SEND_END:
                rdy_edge_clear();       /* the next edge is the next report */
                if (xfer_start(REG_END, &any, 1, 0, XFER_TIMEOUT_US))
                        go(ST_END);
                return;

        case ST_END:
                r = xfer_poll();
                if (r == X_BUSY)
                        return;
                if (r != X_OK)
                        failed();
                else
                        go(ST_WAIT_RDY);
                return;
        }
}
