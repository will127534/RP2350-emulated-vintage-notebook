/* Clocks, voltage regulator, PWM, I2C, UART console, and the QMI / PSRAM / flash model of the virtual board.
 *
 * QMI: direct-mode transfers on CS1 (GPIO0 = XIP_CS1) reach the PSRAM model only if the wiring says the PSRAM's
 * CE# is on GPIO0 and GPIO0 is function-selected as XIP_CS1. The PSRAM model is the ISSI IS66WVS16M8FBLL-104NLI
 * (datasheet rev A 01/16/2025): Read ID 9Fh in SPI mode returns MF ID 9Dh then KGD 5Dh (p.18), then EID (not
 * documented; returns 00h). Commands 66h/99h reset, 35h enters QPI. When the firmware programs the M1 window the
 * timing is checked against the datasheet: SCK <= 104 MHz (Table 4.1, EBh / 38h), CS low time <= tCEM 4 us
 * (p.29), quad read EBh with 6 wait cycles, quad write 38h, 1 KB page (wrap) - PAGEBREAK 1024.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "sim.h"
#include "sim_internal.h"

#include "pico.h"
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/pwm.h"
#include "hardware/uart.h"
#include "hardware/vreg.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/ioqspi.h"
#include "hardware/structs/xip_ctrl.h"
#include "hardware/structs/powman.h"

/* ---------------------------------------------------------------- clocks / vreg */
static uint32_t clk_sys_hz = 150000000u;
static enum vreg_voltage vreg_v = VREG_VOLTAGE_1_10;

uint32_t sim_clk_sys_hz(void) { return clk_sys_hz; }

uint32_t clock_get_hz(clock_handle_t c)
{
        switch (c) {
        case clk_sys: return clk_sys_hz;
        case clk_peri: return clk_sys_hz;
        case clk_ref: return 12000000u;
        case clk_usb: return 48000000u;
        case clk_adc: return 48000000u;
        default: return clk_sys_hz;
        }
}

bool set_sys_clock_khz(uint32_t khz, bool required)
{
        (void)required;
        /* RP2350 datasheet: 150 MHz rated at 1.10 V; the firmware runs 300 MHz at a raised VREG. Only record. */
        clk_sys_hz = khz * 1000u;
        sim_note("clocks", "clk_sys_hz", "%u", clk_sys_hz);
        sim_log("clocks", "clk_sys = %u Hz (vreg code %d)", clk_sys_hz, (int)vreg_v);
        return true;
}

void vreg_set_voltage(enum vreg_voltage v)
{
        vreg_v = v;
        sim_note("clocks", "vreg_code", "%d", (int)v);
}
enum vreg_voltage vreg_get_voltage(void) { return vreg_v; }

/* ---------------------------------------------------------------- UART / stdio */
uart_inst_t sim_uart_inst[2] = { { 0, false, 0 }, { 1, false, 0 } };

bool stdio_init_all(void)
{
        sim_uart_inst[0].enabled = true;
        sim_uart_inst[0].baud = PICO_DEFAULT_UART_BAUD_RATE;
        /* the console UART must be function-selected on its pins like the SDK does */
        gpio_set_function(PICO_DEFAULT_UART_TX_PIN, GPIO_FUNC_UART);
        gpio_set_function(PICO_DEFAULT_UART_RX_PIN, GPIO_FUNC_UART);
        setvbuf(stdout, NULL, _IOLBF, 4096);
        return true;
}
void setup_default_uart(void) { stdio_init_all(); }
uint uart_init(uart_inst_t *u, uint baud) { u->enabled = true; u->baud = baud; return baud; }
void uart_deinit(uart_inst_t *u) { u->enabled = false; }
bool uart_is_enabled(uart_inst_t *u) { return u->enabled; }
void uart_puts(uart_inst_t *u, const char *s) { if (u->enabled) { fputs(s, stdout); fflush(stdout); } }
void uart_putc(uart_inst_t *u, char c) { if (u->enabled) putchar(c); }
void uart_putc_raw(uart_inst_t *u, char c) { uart_putc(u, c); }
void uart_write_blocking(uart_inst_t *u, const uint8_t *s, size_t n) { if (u->enabled) fwrite(s, 1, n, stdout); }

/* console RX queue: filled by sim_main.c (stdin thread, scenario) */
static char rxq[8192];
static volatile unsigned rx_head, rx_tail;
static CRITICAL_SECTION rx_lock;
static bool rx_lock_init;

void sim_uart_rx_push(const char *text)
{
        if (!rx_lock_init) {
                InitializeCriticalSection(&rx_lock);
                rx_lock_init = true;
        }
        EnterCriticalSection(&rx_lock);
        for (; *text; text++)
                if (rx_head - rx_tail < sizeof(rxq))
                        rxq[rx_head++ % sizeof(rxq)] = *text;
        LeaveCriticalSection(&rx_lock);
}

int getchar_timeout_us(uint32_t timeout_us)
{
        uint64_t end = time_us_64() + timeout_us;
        for (;;) {
                if (rx_head != rx_tail) {
                        char c = rxq[rx_tail % sizeof(rxq)];
                        rx_tail++;
                        return (unsigned char)c;
                }
                if (time_us_64() >= end)
                        return PICO_ERROR_TIMEOUT;
                tight_loop_contents();
        }
}
bool uart_is_readable(uart_inst_t *u) { (void)u; return rx_head != rx_tail; }
char uart_getc(uart_inst_t *u) { (void)u; int c; while ((c = getchar_timeout_us(1000)) < 0) {} return (char)c; }

/* ---------------------------------------------------------------- PWM */
struct pwm_slice { bool en; uint32_t div; uint32_t top; bool phase_correct; uint16_t cc[2]; };
static struct pwm_slice slices[12];

pwm_config pwm_get_default_config(void) { pwm_config c = { 0, 1u << 4, 0xffffu }; return c; }

void pwm_init(uint s, pwm_config *c, bool start)
{
        slices[s].div = c->div ? c->div : 16u;
        slices[s].top = c->top;
        slices[s].phase_correct = (c->csr & 2u) != 0;
        slices[s].en = start;
}
void pwm_set_wrap(uint s, uint16_t wrap) { slices[s].top = wrap; }
void pwm_set_chan_level(uint s, uint ch, uint16_t lvl) { slices[s].cc[ch & 1u] = lvl; }
void pwm_set_gpio_level(uint g, uint16_t lvl) { slices[pwm_gpio_to_slice_num(g)].cc[g & 1u] = lvl; }
void pwm_set_enabled(uint s, bool en)
{
        slices[s].en = en;
        sim_log("pwm", "slice %u %s: div %u.%u top %u", s, en ? "on" : "off", slices[s].div >> 4, slices[s].div & 15u,
                slices[s].top);
}
void pwm_set_clkdiv_int_frac(uint s, uint8_t i, uint8_t f) { slices[s].div = ((uint32_t)i << 4) | (f & 15u); }

double sim_pwm_freq_on_gpio(int gpio, double *duty)
{
        if (gpio < 0 || gpio >= SIM_NUM_GPIO || gpio_get_function((uint)gpio) != GPIO_FUNC_PWM)
                return 0.0;
        struct pwm_slice *s = &slices[pwm_gpio_to_slice_num((uint)gpio)];
        if (!s->en)
                return 0.0;
        double period = (double)(s->top + 1u) * (s->phase_correct ? 2.0 : 1.0);
        double f = (double)clk_sys_hz / ((double)s->div / 16.0) / period;
        if (duty)
                *duty = (double)s->cc[gpio & 1] / (double)(s->top + 1u);
        return f;
}

/* ---------------------------------------------------------------- I2C */
i2c_inst_t sim_i2c_inst[2] = { { 0, 0, false }, { 1, 0, false } };

#define MAX_I2C_TARGETS 16
static sim_i2c_target_t targets[MAX_I2C_TARGETS];
static unsigned ntargets;

void sim_i2c_add_target(const sim_i2c_target_t *t)
{
        if (ntargets < MAX_I2C_TARGETS)
                targets[ntargets++] = *t;
        sim_log("i2c", "target %s at 0x%02x on SDA GPIO%d / SCL GPIO%d", t->name ? t->name : "?", t->addr, t->sda_gpio,
                t->scl_gpio);
}

/* RP2350 I2C function on GPIO n: instance (n >> 1) & 1, SDA when n is even. */
bool sim_i2c_pins_for(int inst, int *sda, int *scl)
{
        *sda = *scl = -1;
        for (int g = 0; g < SIM_NUM_GPIO; g++) {
                if (gpio_get_function((uint)g) != GPIO_FUNC_I2C || ((g >> 1) & 1) != inst)
                        continue;
                if (g & 1)
                        *scl = g;
                else
                        *sda = g;
        }
        return *sda >= 0 && *scl >= 0;
}

uint i2c_init(i2c_inst_t *i2c, uint baud)
{
        i2c->enabled = true;
        i2c->baud = baud;
        sim_note("i2c", i2c->index ? "i2c1_baud" : "i2c0_baud", "%u", baud);
        return baud;
}
void i2c_deinit(i2c_inst_t *i2c) { i2c->enabled = false; }
uint i2c_set_baudrate(i2c_inst_t *i2c, uint baud) { i2c->baud = baud; return baud; }

static sim_i2c_target_t *i2c_find(i2c_inst_t *i2c, uint8_t addr, const char *op)
{
        int sda, scl;
        if (!i2c->enabled) {
                sim_fail("i2c", "%s on I2C%d before i2c_init", op, i2c->index);
                return NULL;
        }
        if (!sim_i2c_pins_for(i2c->index, &sda, &scl)) {
                sim_fail("i2c", "%s on I2C%d: no SDA/SCL pin is function-selected for that instance", op, i2c->index);
                return NULL;
        }
        int pull_ohms = 0;
        if (sim_wiring_pull(sda, &pull_ohms) <= 0 && sim_gpio_pad_pull(sda) <= 0)
                sim_fail("i2c", "I2C%d SDA GPIO%d has no pull-up (netlist or pad)", i2c->index, sda);
        if (sim_wiring_pull(scl, &pull_ohms) <= 0 && sim_gpio_pad_pull(scl) <= 0)
                sim_fail("i2c", "I2C%d SCL GPIO%d has no pull-up (netlist or pad)", i2c->index, scl);
        for (unsigned i = 0; i < ntargets; i++)
                if (targets[i].addr == addr && targets[i].sda_gpio == sda && targets[i].scl_gpio == scl)
                        return &targets[i];
        static unsigned logged;
        if (logged++ < 20)
                sim_log("i2c", "%s 0x%02x on I2C%d (SDA %d, SCL %d): no device answers (NACK)", op, addr, i2c->index, sda, scl);
        return NULL;
}

int i2c_write_timeout_us(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len, bool nostop, uint timeout_us)
{
        (void)timeout_us;
        sim_hw_access();
        sim_lock();
        sim_i2c_target_t *t = i2c_find(i2c, addr, "write");
        int n = t ? t->write(t->ctx, src, len, !nostop) : -1;
        sim_unlock();
        if (n < 0)
                return PICO_ERROR_GENERIC;
        return n == (int)len ? (int)len : PICO_ERROR_GENERIC;
}

int i2c_read_timeout_us(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop, uint timeout_us)
{
        (void)timeout_us;
        sim_hw_access();
        sim_lock();
        sim_i2c_target_t *t = i2c_find(i2c, addr, "read");
        int n = t ? t->read(t->ctx, dst, len, !nostop) : -1;
        sim_unlock();
        if (n < 0)
                return PICO_ERROR_GENERIC;
        return n;
}

int i2c_write_blocking(i2c_inst_t *i, uint8_t a, const uint8_t *s, size_t n, bool ns) { return i2c_write_timeout_us(i, a, s, n, ns, 0); }
int i2c_read_blocking(i2c_inst_t *i, uint8_t a, uint8_t *d, size_t n, bool ns) { return i2c_read_timeout_us(i, a, d, n, ns, 0); }
int i2c_write_blocking_until(i2c_inst_t *i, uint8_t a, const uint8_t *s, size_t n, bool ns, absolute_time_t u) { (void)u; return i2c_write_timeout_us(i, a, s, n, ns, 0); }
int i2c_read_blocking_until(i2c_inst_t *i, uint8_t a, uint8_t *d, size_t n, bool ns, absolute_time_t u) { (void)u; return i2c_read_timeout_us(i, a, d, n, ns, 0); }

/* ---------------------------------------------------------------- QMI, PSRAM, flash */
qmi_hw_t sim_qmi_regs;
io_qspi_hw_t sim_ioqspi_regs;
xip_ctrl_hw_t sim_xip_ctrl_regs;
powman_hw_t sim_powman_regs;

#define TX_EMPTY_MARK 0xffffffffu
static uint32_t prev_csr;
static int psram_byte_idx = -1;         /* bytes into the current CS1 transfer, -1 = CS high */
static uint8_t psram_cmd;
static bool psram_qpi, psram_rsten;
static uint32_t prev_m1_timing, prev_m1_rcmd, prev_m1_wcmd, prev_xip_ctrl;
static bool psram_wiring_ok;
static uint8_t *psram_mem;
static size_t psram_size = 16u << 20;   /* IS66WVS16M8FBLL: 16 MB */

static uint8_t psram_respond(uint8_t tx)
{
        int i = psram_byte_idx++;
        if (i == 0) {
                psram_cmd = tx;
                if (psram_qpi && tx != 0xf5 && tx != 0x66 && tx != 0x99)
                        sim_log("psram", "direct-mode command %02Xh while the PSRAM is in QPI mode (sent 1 bit wide)", tx);
                switch (tx) {
                case 0x66: psram_rsten = true; break;
                case 0x99:
                        if (psram_rsten) {
                                psram_qpi = false;
                                sim_log("psram", "reset (66h 99h)");
                        } else
                                sim_fail("psram", "RESET 99h without RESET ENABLE 66h first (DS Table 4.1)");
                        psram_rsten = false;
                        break;
                case 0x35: psram_qpi = true; psram_rsten = false; sim_log("psram", "enter QPI (35h)"); break;
                case 0xf5: psram_qpi = false; psram_rsten = false; break;
                case 0x9f: psram_rsten = false; break;
                default:
                        psram_rsten = false;
                        sim_log("psram", "direct-mode command %02Xh", tx);
                }
                return 0xff;
        }
        if (psram_cmd == 0x9f && !psram_qpi) {
                /* SPI Read ID: 24 address bits (don't care), no wait, then MF ID, KGD, EID[47:0] (DS p.18) */
                if (i >= 1 && i <= 3)
                        return 0xff;
                if (i == 4)
                        return 0x9d;
                if (i == 5)
                        return 0x5d;
                return 0x00;    /* EID: content not documented by ISSI */
        }
        return 0xff;
}

static void qmi_check_m1(void)
{
        qmi_hw_t *q = &sim_qmi_regs;
        uint32_t t = q->m[1].timing;
        uint32_t clkdiv = (t & QMI_M1_TIMING_CLKDIV_BITS) >> QMI_M1_TIMING_CLKDIV_LSB;
        uint32_t maxsel = (t & QMI_M1_TIMING_MAX_SELECT_BITS) >> QMI_M1_TIMING_MAX_SELECT_LSB;
        uint32_t mindesel = (t & QMI_M1_TIMING_MIN_DESELECT_BITS) >> QMI_M1_TIMING_MIN_DESELECT_LSB;
        uint32_t pagebreak = (t & QMI_M1_TIMING_PAGEBREAK_BITS) >> QMI_M1_TIMING_PAGEBREAK_LSB;
        if (!clkdiv)
                clkdiv = 256;
        double sck = (double)clk_sys_hz / clkdiv;
        double tsel_us = maxsel * 64.0 / clk_sys_hz * 1e6;
        sim_note("psram", "sck_hz", "%.0f", sck);
        sim_note("psram", "max_select_us", "%.3f", tsel_us);
        sim_note("psram", "min_deselect_cycles", "%u", mindesel);
        if (sck > 104e6)
                sim_fail("psram", "PSRAM SCK %.1f MHz exceeds 104 MHz (IS66WVS16M8FBLL DS Table 4.1)", sck / 1e6);
        if (maxsel == 0)
                sim_fail("psram", "M1 MAX_SELECT = 0 (no CS low limit); the PSRAM needs tCEM <= 4 us (DS p.29)");
        else if (tsel_us > 4.0)
                sim_fail("psram", "M1 MAX_SELECT allows CS low for %.2f us; tCEM is 4 us max up to 85 C (DS p.29)", tsel_us);
        if (pagebreak != QMI_M1_TIMING_PAGEBREAK_VALUE_1024)
                sim_fail("psram", "M1 PAGEBREAK = %u, the PSRAM wraps at 1024-byte pages (DS 4.2)", pagebreak);
        if (mindesel * (1.0 / clk_sys_hz) < 1.0 / sck)
                sim_fail("psram", "M1 MIN_DESELECT %u sys clocks is shorter than tCPH = 1 tCLK (DS p.29)", mindesel);
}

static void qmi_check_m1_cmds(void)
{
        qmi_hw_t *q = &sim_qmi_regs;
        uint32_t rf = q->m[1].rfmt, wf = q->m[1].wfmt;
        uint32_t dummy = (rf & QMI_M1_RFMT_DUMMY_LEN_BITS) >> QMI_M1_RFMT_DUMMY_LEN_LSB;
        uint32_t dummy_w = (rf & QMI_M1_RFMT_DUMMY_WIDTH_BITS) >> QMI_M1_RFMT_DUMMY_WIDTH_LSB;
        uint32_t pfx_w = (rf & QMI_M1_RFMT_PREFIX_WIDTH_BITS) >> QMI_M1_RFMT_PREFIX_WIDTH_LSB;
        /* DUMMY_LEN counts in units of 4 bits: 6 cycles x 4 bits (quad) = 24 bits = value 6 */
        uint32_t dummy_cycles = dummy * 4u / (dummy_w == QMI_M1_RFMT_DUMMY_WIDTH_VALUE_Q ? 4u :
                                               dummy_w == QMI_M1_RFMT_DUMMY_WIDTH_VALUE_D ? 2u : 1u);
        sim_note("psram", "read_cmd", "%02Xh, %u wait cycles", (unsigned)q->m[1].rcmd & 0xffu, dummy_cycles);
        if ((q->m[1].rcmd & 0xffu) == 0xeb && dummy_cycles != 6)
                sim_fail("psram", "quad read EBh with %u wait cycles; the datasheet requires 6 (Table 4.1)", dummy_cycles);
        if ((q->m[1].rcmd & 0xffu) != 0xeb && (q->m[1].rcmd & 0xffu) != 0x0b && (q->m[1].rcmd & 0xffu) != 0x03)
                sim_fail("psram", "M1 read command %02Xh is not a PSRAM read command", (unsigned)q->m[1].rcmd & 0xffu);
        if ((q->m[1].wcmd & 0xffu) != 0x38 && (q->m[1].wcmd & 0xffu) != 0x02)
                sim_fail("psram", "M1 write command %02Xh is not a PSRAM write command", (unsigned)q->m[1].wcmd & 0xffu);
        if (!psram_qpi && pfx_w == QMI_M1_RFMT_PREFIX_WIDTH_VALUE_Q)
                sim_fail("psram", "M1 sends the command 4 bits wide but the PSRAM was not put in QPI mode (35h)");
        (void)wf;
}

void sim_periph_sync_regs(void)
{
        qmi_hw_t *q = &sim_qmi_regs;
        uint32_t csr = q->direct_csr;
        bool cs1 = csr & QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
        bool prev_cs1 = prev_csr & QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
        if (cs1 && !prev_cs1) {
                psram_byte_idx = 0;
                if (!psram_wiring_ok)
                        sim_fail("psram", "CS1 asserted but the PSRAM CE# is not on GPIO0 / GPIO0 is not XIP_CS1");
                else if (gpio_get_function(0) != GPIO_FUNC_XIP_CS1)
                        sim_fail("psram", "CS1 asserted while GPIO0 is not function-selected as XIP_CS1");
        }
        if (!cs1 && prev_cs1)
                psram_byte_idx = -1;
        uint32_t tx = q->direct_tx;
        if (tx != TX_EMPTY_MARK) {
                uint8_t rx = 0xff;
                if (!(csr & QMI_DIRECT_CSR_EN_BITS))
                        sim_fail("qmi", "DIRECT_TX written while direct mode is not enabled");
                else if (cs1 && psram_byte_idx >= 0 && gpio_get_function(0) == GPIO_FUNC_XIP_CS1 && psram_wiring_ok)
                        rx = psram_respond((uint8_t)tx);
                *(volatile uint32_t *)&q->direct_rx = rx;
                q->direct_tx = TX_EMPTY_MARK;
        }
        /* never busy, TX always empty, RX has data after a transfer */
        csr &= ~QMI_DIRECT_CSR_BUSY_BITS;
        csr |= QMI_DIRECT_CSR_TXEMPTY_BITS;
        q->direct_csr = csr;
        prev_csr = csr;

        if (q->m[1].timing != prev_m1_timing) {
                prev_m1_timing = q->m[1].timing;
                qmi_check_m1();
        }
        if (q->m[1].rcmd != prev_m1_rcmd || q->m[1].wcmd != prev_m1_wcmd) {
                prev_m1_rcmd = q->m[1].rcmd;
                prev_m1_wcmd = q->m[1].wcmd;
                if (prev_m1_rcmd && prev_m1_wcmd)
                        qmi_check_m1_cmds();
        }
        if (sim_xip_ctrl_regs.ctrl != prev_xip_ctrl) {
                prev_xip_ctrl = sim_xip_ctrl_regs.ctrl;
                if (prev_xip_ctrl & XIP_CTRL_WRITABLE_M1_BITS)
                        sim_log("psram", "XIP M1 writable: PSRAM window at 0x11000000 in use");
        }
        /* QSPI_SS pad (io[1]) is never mid-transfer from the core's point of view */
        *(volatile uint32_t *)&sim_ioqspi_regs.io[1].status = IO_QSPI_GPIO_QSPI_SS_STATUS_OUTTOPAD_BITS;
}

/* fixed host memory at the RP2350 addresses the firmware uses as raw pointers */
static void *map_at(uintptr_t addr, size_t size, const char *what)
{
        void *p = VirtualAlloc((void *)addr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (p != (void *)addr)
                sim_panic("could not map %s at 0x%08llx (%lu)", what, (unsigned long long)addr, GetLastError());
        return p;
}

void sim_periph_init(void)
{
        uint8_t *xip = map_at(0x10000000u, 16u << 20, "flash XIP window");
        memset(xip, 0xff, 16u << 20);
        psram_mem = map_at(0x11000000u, psram_size, "PSRAM window");
        memset(psram_mem, 0xa5, psram_size);   /* PSRAM powers up with undefined content */
        map_at(0x14000000u, 1u << 20, "XIP no-cache alias");
        sim_qmi_regs.direct_tx = TX_EMPTY_MARK;
        sim_qmi_regs.m[0].timing = 0x40000202u; /* boot ROM default-ish: clkdiv 2 */
        sim_powman_regs.chip_reset = 0;         /* power-on reset */

        int ce = sim_wire("psram", "CE#");
        psram_wiring_ok = (ce == 0);
        if (!psram_wiring_ok)
                sim_fail("psram", "PSRAM CE# resolves to %d, not GPIO0 (XIP_CS1)", ce);
        sim_note("psram", "part", "IS66WVS16M8FBLL-104NLI, %u MB", (unsigned)(psram_size >> 20));
}
