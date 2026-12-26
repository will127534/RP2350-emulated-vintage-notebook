/*
 * TI TLV320AIC3100 audio codec model for the virtual notebook board.
 *
 * Written from the datasheet (TI SLAS667C, November 2009, revised October 2016), not from the firmware: the
 * point is that a firmware or wiring mistake shows up as a check failure here. Section / table numbers in the
 * messages refer to SLAS667C.
 *
 * What is modelled
 *   - Pins: the codec asks the board wiring for its pins by the datasheet pin names (Table 4-1).
 *   - RESET (7.3.2, 7.3.3): low >= 10 ns resets everything; I2C accesses while RESET is low, or less than 1 ms
 *     after RESET goes high or after a software reset (internal initialisation), are NACKed and reported.
 *   - I2C target at 0x18 (7.3.13.3.1): page register 0 on every page, register auto-increment on writes and reads,
 *     full register file for pages 0, 1, 3, 4, 5, 8, 9, 12, 13 with the reset values of the register tables
 *     (codec_aic3100_regs.h, generated from the PDF), read-only bits, self-clearing software reset, sticky flags
 *     cleared on read, power / gain-applied / DAC flags derived from what was written and from time. Writes to
 *     reserved pages / registers / bits and the PLL D-register write order are checked. Every register write
 *     (and read) is logged to <out>/codec_regs.log.
 *   - Clock tree (7.3.11, Table 7-41, Equations 9-11): CODEC_CLKIN from MCLK / BCLK / PLL (P, R, J, D),
 *     NDAC, MDAC, DOSR -> DAC_fS; PLL input/output ranges, maximum clock frequencies, DOSR multiple of the
 *     interpolation ratio of the selected PRB_Px block, PLL lock time (7.3.4), power-up order of PLL and
 *     dividers, MCLK measured with sim_pwm_freq_on_gpio(), BCLK / WCLK measured from pin edges.
 *   - Audio serial interface (7.3.13.1): I2S / LJF / RJF / DSP, word length, data offset, BCLK inversion; DIN
 *     sampled on the edge the format requires, frames on WCLK, BCLK count per WCLK half checked, slave timing
 *     (BCLK high / low, DIN and WCLK setup / hold, section 5.8). Samples go to <out>/audio_raw.wav (everything)
 *     and <out>/audio.wav (only while the DAC channel is powered, clocked and unmuted, with the DAC data-path
 *     routing of page 0 / register 63 applied).
 *   - Timers (7.3.12): power-on time of the output drivers, headset debounce and INT pulse widths run from
 *     the interval-timer clock (internal 8.2 MHz / 8, or MCLK / page 3 register 16 divider).
 *   - Headset detection and INT1 / INT2 on GPIO1 / DOUT (7.3.10.5, 7.3.10.6) through
 *     codec_aic3100_inject_headset().
 * Not modelled: the ADC path, miniDSP/PRB filtering, DRC, beep generator, analog output levels, master mode
 * clock generation (reported if programmed), secondary audio interface.
 */
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../hal/sim.h"
#include "codec_aic3100.h"
#include "codec_aic3100_regs.h"

#define COMP            "codec"
#define AIC_I2C_ADDR    0x18u           /* 7.3.13.3.1: "The I2C address assigned to the TLV320AIC3100 is 001 1000" */
#define NONE            UINT64_MAX
#define MS              1000000ull

/* ------------------------------------------------------------------ datasheet limits (SLAS667C) */
#define T_RESET_LOW_MIN_NS      10u             /* 7.3.2 */
#define T_INIT_NS               (1 * MS)        /* 7.3.3: initialisation within 1 ms after reset */
#define T_PLL_LOCK_NS           (10 * MS)       /* 7.3.4: ~10 ms after PLL power-up */
#define MCLK_MAX_HZ             50e6            /* 5.3: MCLK <= 50 MHz (IOVDD = 3.3 V) */
#define PLLIN_MIN_HZ            512e3           /* Eq. 10 */
#define PLLIN_MAX_HZ            20e6            /* Eq. 10 / 11 */
#define PLLIN_DFRAC_MIN_HZ      10e6            /* Eq. 11 (D != 0) */
#define PLL_OUT_MIN_HZ          80e6
#define PLL_OUT_MAX_HZ          110e6
#define CODEC_CLKIN_MAX_HZ      110e6           /* Table 7-41 */
#define DAC_CLK_MAX_HZ          49.152e6
#define DAC_PRB_CLK_MAX_HZ      49.152e6
#define DAC_PRB_CLK_DRC_MAX_HZ  48e6
#define DAC_MOD_CLK_MAX_HZ      6.758e6
#define DAC_FS_MAX_HZ           192e3
#define DAC_FS_MIN_HZ           8e3             /* 7.3.10.1: "supports data rates from 8 kHz to 192 kHz" */
#define BCLK_HL_MIN_NS          35              /* 5.8 tH(BCLK), tL(BCLK) */
#define TIMER_NOMINAL_HZ        1.025e6         /* 7.3.12: internal 8.2 MHz / 8; tables assume this */
#define INT_PULSE_NS            (2 * MS)        /* Table 7-89: 2 ms pulse, 4 ms period */
#define INT_PERIOD_NS           (4 * MS)
#define FS_MISMATCH_FAIL_PPM    1000.0          /* WCLK vs DAC_fS: beyond this, sample slips are gross */

/* Page 1 / register 33 D6-D3: driver power-on time (us, at the nominal timer clock) */
static const double hp_on_time_us[16] = {
        0, 15.3, 153, 1530, 15300, 76200, 153000, 304000, 610000, 1220000, 3040000, 6100000, -1, -1, -1, -1
};
/* Page 1 / register 34 D6-D4: speaker power-up wait time (ms) */
static const double spk_wait_ms[8] = { 0, 3.04, 7.62, 12.2, 15.3, 19.8, 24.4, 30.5 };
/* Page 0 / register 67 D4-D2: headset-detect debounce (ms) */
static const double hs_debounce_ms[8] = { 16, 32, 64, 128, 256, 512, -1, -1 };

enum { FMT_I2S = 0, FMT_DSP = 1, FMT_RJF = 2, FMT_LJF = 3 };
static const char *const fmt_name[4] = { "I2S", "DSP", "RJF", "LJF" };

#define RING_FRAMES     16384u
struct frame { int16_t l, r; uint8_t flags; };

struct wav { FILE *f; uint32_t frames; const char *name; };

static struct codec {
        bool inited;
        /* wiring */
        int g_sda, g_scl, g_mclk, g_bclk, g_wclk, g_din, g_dout, g_reset, g_gpio1;
        double avdd, iovdd;
        char vol_net[96];
        int  volpin_mv;                 /* -1: derive */

        /* reset */
        bool in_reset;
        bool reset_seen;                /* RESET was low at least once since power-up */
        uint64_t t_reset_fall;
        uint64_t access_ok_ns;          /* accesses before this are inside the initialisation phase */

        /* register file */
        uint8_t r[256][128];
        uint8_t page, ptr;
        int last_w_page, last_w_reg;
        bool d_msb_pending;
        uint16_t pll_d;                 /* latched D */

        /* power state, from writes */
        bool pll_pwr, ndac_pwr, mdac_pwr, dacl_pwr, dacr_pwr, hpl_pwr, hpr_pwr, spk_pwr;
        uint64_t t_pll, t_dacl, t_dacr, t_hpl, t_hpr, t_spk;
        uint64_t hpl_ready, hpr_ready, spk_ready;       /* flag-set times (NONE: never) */
        uint64_t dacl_off_until, dacr_off_until;        /* DAC power-down sequence still running */
        bool dac_ever_on;
        uint64_t gate_l_from, gate_r_from;              /* audio.wav gating */
        uint8_t gate_bits;
        double vol_target_db[2];
        uint64_t vol_settle[2];

        /* flags / interrupts */
        uint8_t sticky44;
        int hs_phys;                    /* physical jack state (inject) */
        int hs_reported;                /* state seen by the detection logic */
        int hs_pending;                 /* -1: none */
        uint64_t hs_due;
        struct { bool active, repeat; uint64_t t0; } intr[2];

        /* class-D overcurrent (inject): the stage latches off until a power-stage reset (SLAS667C 7.3.10.12.2) */
        bool spk_short_phys;            /* fault present on SPKP / SPKM (persists across codec resets) */
        bool spk_tripped;               /* latched shutdown: page 1 / reg 32 D0 reads 1 while powered */
        int spk_trips, spk_stage_resets, spk_resets_into_fault;
        double spk_peak_a_max;          /* worst-case peak speaker current seen with the speaker powered */
        uint8_t spk_peak_r38, spk_peak_r42;
        int gpio1_drive, dout_drive;

        /* clocks */
        double mclk_hz, mclk_duty;
        uint64_t t_mclk_poll;
        bool tree_noted;

        /* logging / failures */
        FILE *reglog;
        char keys[160][40];
        int nkeys;
        int nadvice;

        /* ---- audio interface (hot path) ---- */
        int fmt, wlen, offset, idx_base, sample_level;  /* sample_level: BCLK level after the sampling edge */
        bool bclk_out, wclk_out;
        int bclk_lvl, wclk_lvl, din_lvl;
        uint64_t t_bclk_rise, t_bclk_fall, t_din, t_wclk, t_sample;
        int last_w, half_w, bitcnt;
        bool half_valid, have_left, cur_l_bad, dsp_active;
        uint32_t word, word_r;
        uint64_t sr;
        int16_t cur_l;
        int nominal_bits;
        uint64_t frames, frames_bad, halves_bad, frames_gated, frames_while_dac_unready;
        uint64_t min_bclk_high, min_bclk_low, min_din_setup, min_din_hold, min_wclk_setup, min_wclk_hold;
        uint64_t bclk_per_sum, bclk_per_n, bclk_per_min, bclk_per_max;
        uint64_t wclk_per_sum, wclk_per_n, wclk_per_min, wclk_per_max, t_wclk_rise;
        int32_t peak_l, peak_r;
        struct frame ring[RING_FRAMES];
        unsigned ring_n;
        struct wav wav_raw, wav_dac;
} S;

/* ------------------------------------------------------------------ helpers */
static uint8_t P0(unsigned reg) { return S.r[0][reg]; }
static uint8_t P1(unsigned reg) { return S.r[1][reg]; }

static int page_index(unsigned page)
{
        for (int i = 0; i < AIC_NPAGES; i++)
                if (aic_page_ids[i] == page)
                        return i;
        return -1;
}

static const char *reg_name(unsigned page, unsigned reg)
{
        if (reg == 0)
                return "Page Control";
        if (page == 0 && reg < 128)
                return aic_names_p0[reg];
        if (page == 1 && reg < 128)
                return aic_names_p1[reg];
        if (page == 3 && reg == 16)
                return "Timer Clock MCLK Divider";
        if (page == 4 || page == 5)
                return "ADC coefficient";
        if (page == 8 || page == 9 || page == 12 || page == 13)
                return "DAC coefficient";
        return "?";
}

static double ms_of(uint64_t ns) { return (double)ns / 1e6; }

static bool key_seen(const char *key)
{
        for (int i = 0; i < S.nkeys; i++)
                if (!strcmp(S.keys[i], key))
                        return true;
        if (S.nkeys < (int)(sizeof(S.keys) / sizeof(S.keys[0]))) {
                snprintf(S.keys[S.nkeys], sizeof(S.keys[0]), "%s", key);
                S.nkeys++;
        }
        return false;
}

static void reglog_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void reglog_line(const char *fmt, ...)
{
        if (!S.reglog)
                return;
        va_list ap;
        va_start(ap, fmt);
        vfprintf(S.reglog, fmt, ap);
        va_end(ap);
        fputc('\n', S.reglog);
}

/* A datasheet rule broken: report once per key. */
static void violation(const char *key, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void violation(const char *key, const char *fmt, ...)
{
        char buf[1024];
        va_list ap;

        if (key_seen(key))
                return;
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        sim_fail(COMP, "[%s] %s", key, buf);
        sim_log(COMP, "FAIL [%s] %s", key, buf);
        reglog_line("%14.6f ms  FAIL [%s] %s", ms_of(sim_now_ns()), key, buf);
}

/* Worth knowing, not a datasheet violation: log and record as a note, once per key. */
static void advisory(const char *key, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void advisory(const char *key, const char *fmt, ...)
{
        char buf[1024];
        va_list ap;

        if (key_seen(key))
                return;
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        sim_note(COMP, key, "%s", buf);
        sim_log(COMP, "NOTE [%s] %s", key, buf);
        reglog_line("%14.6f ms  NOTE [%s] %s", ms_of(sim_now_ns()), key, buf);
        S.nadvice++;
}

/* "+3V3" -> 3.3, "/audio/+1V8_CODEC" -> 1.8, "+5V" -> 5.0; <= 0 if no voltage in the name. */
static double volts_from_net(const char *net)
{
        if (!net)
                return -1;
        for (const char *p = net; *p; p++) {
                if (*p >= '0' && *p <= '9') {
                        const char *q = p;
                        int whole = 0;
                        while (*q >= '0' && *q <= '9')
                                whole = whole * 10 + (*q++ - '0');
                        if (*q == 'V' || *q == 'v') {
                                double v = whole;
                                q++;
                                double scale = 0.1;
                                while (*q >= '0' && *q <= '9') {
                                        v += (*q++ - '0') * scale;
                                        scale /= 10;
                                }
                                return v;
                        }
                        p = q - 1;
                }
        }
        return -1;
}

/* ------------------------------------------------------------------ MCLK */
/* PWM frequency on the MCLK pin, read on demand (register writes, ticker); never from the BCLK hot path. */
static void refresh_mclk(void)
{
        double duty = 0;
        double f = S.g_mclk >= 0 ? sim_pwm_freq_on_gpio(S.g_mclk, &duty) : 0;
        if (fabs(f - S.mclk_hz) > 1.0) {
                uint64_t now = sim_now_ns();
                sim_log(COMP, "MCLK now %.3f Hz (duty %.2f) at %.3f ms", f, duty, ms_of(now));
                reglog_line("%14.6f ms  MCLK %.3f Hz duty %.2f", ms_of(now), f, duty);
        }
        S.mclk_hz = f;
        S.mclk_duty = duty;
}

/* ------------------------------------------------------------------ timers */
static double timer_clk_hz(void)
{
        uint8_t v = S.r[3][16];
        if (v & 0x80) {
                unsigned div = v & 0x7f ? v & 0x7f : 128;
                refresh_mclk();
                return S.mclk_hz / div;
        }
        return 8.2e6 / 8.0;
}

/* Duration of a timer-derived interval whose datasheet value assumes the nominal timer clock. */
static uint64_t timer_ns(double nominal_ns)
{
        double tc = timer_clk_hz();
        if (tc <= 0)
                return NONE;
        return (uint64_t)(nominal_ns * TIMER_NOMINAL_HZ / tc);
}

static void check_timer_clock(const char *user)
{
        uint8_t v = S.r[3][16];
        double tc = timer_clk_hz();

        if (!(v & 0x80))
                return;
        if (tc <= 0) {
                violation("timer-clock-none",
                          "%s needs the interval timer, which runs from MCLK (page 3 / register 16 D7 = 1, the reset "
                          "value) but there is no clock on MCLK: the timer does not run (7.3.12, Figure 7-38)", user);
                return;
        }
        if (tc < 0.5e6 || tc > 2e6)
                violation("timer-clock-divider",
                          "%s uses the interval timer clocked from MCLK / %u = %.3f MHz (page 3 / register 16 = 0x%02x, "
                          "reset value 0x81 = MCLK / 1). SLAS667C 7.3.12: 'The MCLK divider must be set in such a way that "
                          "the divider output is approximately 1 MHz'. All driver power-on times, debounce times and INT "
                          "pulse widths are %.1fx shorter than programmed (e.g. the 304 ms HP power-on time becomes %.1f ms)",
                          user, v & 0x7f ? v & 0x7f : 128, tc / 1e6, v, tc / TIMER_NOMINAL_HZ,
                          304.0 * TIMER_NOMINAL_HZ / tc);
}

/* ------------------------------------------------------------------ clock tree */
struct tree {
        int clkin_src, pll_src;         /* page 0 / register 4 */
        bool pll_used;
        unsigned P, R, J, D, ndac, mdac, dosr, prb;
        double pll_in, pll_out, clkin, dac_clk, dac_mod, fs;
        char filter;                    /* 'A','B','C' or '?' */
        int interp;
        bool src_known;
        const char *src_name;
};

static const char *const clk_src_name[4] = { "MCLK", "BCLK", "GPIO1", "PLL_CLK" };
static const char *const pll_src_name[4] = { "MCLK", "BCLK", "GPIO1", "DIN" };

static double measured_bclk_hz(void)
{
        return S.bclk_per_n ? 1e9 / ((double)S.bclk_per_sum / (double)S.bclk_per_n) : 0;
}

static double measured_wclk_hz(void)
{
        return S.wclk_per_n ? 1e9 / ((double)S.wclk_per_sum / (double)S.wclk_per_n) : 0;
}

static double pin_clock_hz(int src, bool *known)
{
        *known = true;
        switch (src) {
        case 0: refresh_mclk(); return S.mclk_hz;
        case 1: if (!S.bclk_per_n) *known = false; return measured_bclk_hz();
        default: *known = false; return 0;      /* GPIO1 / DIN as clock: not measured */
        }
}

static void compute_tree(struct tree *t)
{
        uint8_t r5 = P0(5);
        memset(t, 0, sizeof(*t));
        t->clkin_src = P0(4) & 3;
        t->pll_src = (P0(4) >> 2) & 3;
        t->pll_used = t->clkin_src == 3;
        t->P = (r5 >> 4) & 7 ? (r5 >> 4) & 7 : 8;
        t->R = r5 & 15 ? r5 & 15 : 16;
        t->J = P0(6) & 0x3f;
        t->D = S.pll_d;
        t->ndac = P0(11) & 0x7f ? P0(11) & 0x7f : 128;
        t->mdac = P0(12) & 0x7f ? P0(12) & 0x7f : 128;
        t->dosr = ((P0(13) & 3u) << 8) | P0(14);
        if (!t->dosr)
                t->dosr = 1024;
        t->prb = P0(60) & 0x1f;
        if (t->prb >= 1 && t->prb <= 6) t->filter = 'A';
        else if (t->prb >= 7 && t->prb <= 16) t->filter = 'B';
        else if (t->prb >= 17 && t->prb <= 22) t->filter = 'C';
        else if (t->prb >= 23 && t->prb <= 25) t->filter = 'A';
        else t->filter = '?';
        t->interp = t->filter == 'A' ? 8 : t->filter == 'B' ? 4 : t->filter == 'C' ? 2 :
                    ((P0(16) & 15) ? (P0(16) & 15) : 16);

        bool known;
        if (t->pll_used) {
                t->pll_in = pin_clock_hz(t->pll_src, &known);
                t->src_name = pll_src_name[t->pll_src];
                t->pll_out = t->pll_in * t->R * (t->J + t->D / 10000.0) / t->P;
                t->clkin = t->pll_out;
        } else {
                t->clkin = pin_clock_hz(t->clkin_src, &known);
                t->src_name = clk_src_name[t->clkin_src];
        }
        t->src_known = known;
        t->dac_clk = t->clkin / t->ndac;
        t->dac_mod = t->dac_clk / t->mdac;
        t->fs = t->dac_mod / t->dosr;
}

static void describe_tree(const struct tree *t, char *buf, size_t n)
{
        if (t->pll_used)
                snprintf(buf, n, "PLL_CLKIN=%s %.6f MHz, P=%u R=%u J=%u D=%u -> PLL_CLK=CODEC_CLKIN %.6f MHz, NDAC=%u -> "
                         "DAC_CLK %.6f MHz, MDAC=%u -> DAC_MOD_CLK %.6f MHz, DOSR=%u -> DAC_fS %.4f Hz (PRB_P%u, filter %c)",
                         t->src_name, t->pll_in / 1e6, t->P, t->R, t->J, t->D, t->pll_out / 1e6, t->ndac,
                         t->dac_clk / 1e6, t->mdac, t->dac_mod / 1e6, t->dosr, t->fs, t->prb, t->filter);
        else
                snprintf(buf, n, "CODEC_CLKIN=%s %.6f MHz, NDAC=%u -> DAC_CLK %.6f MHz, MDAC=%u -> DAC_MOD_CLK %.6f MHz, "
                         "DOSR=%u -> DAC_fS %.4f Hz (PRB_P%u, filter %c)",
                         t->src_name, t->clkin / 1e6, t->ndac, t->dac_clk / 1e6, t->mdac, t->dac_mod / 1e6, t->dosr,
                         t->fs, t->prb, t->filter);
}

/* PLL limits; called at PLL power-up and whenever the DAC is checked. */
static void check_pll(const struct tree *t, const char *when)
{
        if (!t->pll_used && !S.pll_pwr)
                return;
        if (!t->src_known) {
                advisory("pll-input-unmeasured", "%s: PLL_CLKIN = %s cannot be measured yet; PLL range checks deferred",
                         when, t->src_name);
                return;
        }
        if (t->pll_in <= 0) {
                violation("pll-no-input", "%s: PLL powered with PLL_CLKIN = %s but there is no clock on that pin",
                          when, t->src_name);
                return;
        }
        double in_p = t->pll_in / t->P;
        if (t->J == 0)
                violation("pll-j-zero", "%s: PLL J = 0 is reserved (page 0 / register 6, Table 7-52)", when);
        if (t->D > 9999)
                violation("pll-d-range", "%s: PLL D = %u, the datasheet allows 0..9999 (Equation 9)", when, t->D);
        if (t->D == 0) {
                if (in_p < PLLIN_MIN_HZ || in_p > PLLIN_MAX_HZ)
                        violation("pll-in-range", "%s: PLL_CLKIN/P = %.4f MHz, Equation 10 (D = 0) requires "
                                  "512 kHz <= PLL_CLKIN/P <= 20 MHz", when, in_p / 1e6);
                if (t->R * t->J < 4 || t->R * t->J > 259)
                        violation("pll-rj-range", "%s: R x J = %u, Equation 10 (D = 0) requires 4 <= R x J <= 259",
                                  when, t->R * t->J);
        } else {
                if (in_p < PLLIN_DFRAC_MIN_HZ || in_p > PLLIN_MAX_HZ)
                        violation("pll-in-range", "%s: PLL_CLKIN/P = %.4f MHz with D = %u, Equation 11 (D != 0) "
                                  "requires 10 MHz <= PLL_CLKIN/P <= 20 MHz", when, in_p / 1e6, t->D);
                if (t->R != 1)
                        violation("pll-r-frac", "%s: R = %u with D = %u, Equation 11 requires R = 1", when, t->R, t->D);
        }
        if (t->pll_out < PLL_OUT_MIN_HZ || t->pll_out > PLL_OUT_MAX_HZ)
                violation("pll-out-range", "%s: PLL_CLK = PLL_CLKIN x J.D x R / P = %.4f MHz, Equations 10 / 11 require "
                          "80 MHz <= PLL_CLK <= 110 MHz", when, t->pll_out / 1e6);
        if (t->pll_src == 3 && (S.dacl_pwr || S.dacr_pwr))
                violation("pll-din-with-dac", "%s: PLL_CLKIN = DIN while the DAC is used (Table 7-50: 'can be used for the "
                          "system where DAC is not used')", when);
}

static void check_clock_tree(const char *when, uint64_t now)
{
        struct tree t;
        char desc[512];

        compute_tree(&t);
        describe_tree(&t, desc, sizeof(desc));
        sim_log(COMP, "clock tree at %s: %s", when, desc);
        reglog_line("%14.6f ms  clock tree at %s: %s", ms_of(now), when, desc);

        if (!S.ndac_pwr || !S.mdac_pwr)
                violation("dac-dividers-off", "%s: DAC powered with NDAC %s / MDAC %s. SLAS667C 7.3.11: 'For proper "
                          "power-up operation of the DAC channel, DAC_MOD_CLK must be enabled by configuring the NDAC "
                          "and MDAC clock dividers (page 0 / register 11 D7 = 1 and register 12 D7 = 1)'",
                          when, S.ndac_pwr ? "on" : "off", S.mdac_pwr ? "on" : "off");
        if (t.clkin_src == 2)
                advisory("clkin-gpio1", "%s: CODEC_CLKIN = GPIO1; GPIO1 clock input is not measured by the model", when);
        if (t.pll_used) {
                if (!S.pll_pwr)
                        violation("pll-off", "%s: CODEC_CLKIN = PLL_CLK but the PLL is powered down (page 0 / register 5 "
                                  "D7 = 0)", when);
                else if (now - S.t_pll < T_PLL_LOCK_NS)
                        violation("pll-lock", "%s only %.3f ms after PLL power-up; SLAS667C 7.3.4: start-up delay of "
                                  "approximately 10 ms before the clocks are available", when, ms_of(now - S.t_pll));
                check_pll(&t, when);
        }
        if (!t.src_known) {
                advisory("clkin-unmeasured", "%s: CODEC_CLKIN source %s not measurable yet; frequency checks deferred",
                         when, t.src_name);
                return;
        }
        if (t.clkin <= 0) {
                violation("clkin-none", "%s: CODEC_CLKIN = %s but there is no clock on %s", when,
                          t.pll_used ? "PLL_CLK" : t.src_name, t.src_name);
                return;
        }
        if (S.mclk_hz > MCLK_MAX_HZ)
                violation("mclk-max", "MCLK %.3f MHz exceeds 50 MHz (5.3 Recommended Operating Conditions)",
                          S.mclk_hz / 1e6);
        if (t.clkin > CODEC_CLKIN_MAX_HZ)
                violation("clkin-max", "%s: CODEC_CLKIN %.4f MHz > 110 MHz (Table 7-41)", when, t.clkin / 1e6);
        if (t.dac_clk > DAC_CLK_MAX_HZ)
                violation("dac-clk-max", "%s: DAC_CLK = CODEC_CLKIN/NDAC = %.4f MHz > 49.152 MHz (Table 7-41)",
                          when, t.dac_clk / 1e6);
        bool drc = (P0(68) & 0x60) != 0;
        if (t.dac_clk > (drc ? DAC_PRB_CLK_DRC_MAX_HZ : DAC_PRB_CLK_MAX_HZ))
                violation("dac-prb-clk-max", "%s: DAC_PRB_CLK (= DAC_CLK) %.4f MHz > %s (Table 7-41)", when,
                          t.dac_clk / 1e6, drc ? "48 MHz with DRC enabled" : "49.152 MHz");
        if (t.dac_mod > DAC_MOD_CLK_MAX_HZ)
                violation("dac-mod-clk-max", "%s: DAC_MOD_CLK = DAC_CLK/MDAC = %.4f MHz > 6.758 MHz (Table 7-41)",
                          when, t.dac_mod / 1e6);
        if (t.fs > DAC_FS_MAX_HZ)
                violation("dac-fs-max", "%s: DAC_fS %.1f Hz > 192 kHz (Table 7-41)", when, t.fs);
        if (t.fs < DAC_FS_MIN_HZ)
                violation("dac-fs-min", "%s: DAC_fS %.1f Hz < 8 kHz (7.3.10.1: data rates from 8 kHz to 192 kHz)",
                          when, t.fs);
        if (t.prb == 0 || t.prb > 25)
                violation("dac-prb", "%s: page 0 / register 60 selects PRB_P%u, reserved (Table 7-101)", when, t.prb);
        else if (t.dosr % (unsigned)t.interp)
                violation("dosr-multiple", "%s: DOSR = %u is not a multiple of the interpolation ratio %d of filter %c "
                          "(PRB_P%u); Table 7-58/7-59 note: 'DAC OSR must be an integral multiple of the interpolation'",
                          when, t.dosr, t.interp, t.filter, t.prb);
        double fmax = t.filter == 'A' ? 48e3 : t.filter == 'B' ? 96e3 : 192e3;
        if (t.fs > fmax * 1.001)
                advisory("filter-fs", "%s: DAC_fS %.1f Hz above the %.0f kHz the interpolation filter %c is designed for "
                         "(7.3.10.1.2)", when, t.fs, fmax / 1e3, t.filter);
        if (!S.tree_noted && (S.dacl_pwr || S.dacr_pwr)) {
                S.tree_noted = true;
                sim_note(COMP, "clock_tree", "%s", desc);
                sim_note(COMP, "dac_fs_computed_hz", "%.4f", t.fs);
        }
}

/* Divider / PLL power order, after every write to page 0 registers 4, 5, 11, 12. */
static void check_power_order(void)
{
        bool pll_src = (P0(4) & 3) == 3;
        if (pll_src && (S.ndac_pwr || S.mdac_pwr) && !S.pll_pwr)
                violation("seq-pll-first",
                          "%s powered up while CODEC_CLKIN = PLL_CLK (page 0 / register 4 = 0x%02x) and the PLL is powered "
                          "down (page 0 / register 5 D7 = 0). SLAS667C 7.3.11.1: 'If CODEC_CLKIN is derived from the PLL, then "
                          "the PLL must be powered up first and powered down last.'",
                          S.ndac_pwr && S.mdac_pwr ? "NDAC and MDAC dividers" : S.ndac_pwr ? "NDAC divider" : "MDAC divider",
                          P0(4));
        if (S.mdac_pwr && !S.ndac_pwr)
                violation("seq-ndac-mdac", "MDAC divider powered while its parent NDAC divider is powered down (7.3.11: "
                          "root clock dividers power down only after the child dividers)");
}

/* ------------------------------------------------------------------ DAC state, volume, gating */
static int volpin_mv(void)
{
        if (S.volpin_mv >= 0)
                return S.volpin_mv;
        /* Board: VOL/MICDET sits on the headset-mic net, fed from MICBIAS through a resistor. With nothing loading
         * it the pin follows MICBIAS: powered down -> 0 V (assumed), else the programmed MICBIAS voltage. */
        switch (P1(46) & 3) {
        case 1: return 2000;
        case 2: return 2500;
        case 3: return (int)(S.avdd * 1000);
        default: return 0;
        }
}

static int volpin_code(void)
{
        double full_mv = S.avdd * 1000.0 / 2.0;         /* pin range 0 .. AVDD/2 (7.3.10.3, Table 7-33) */
        int code = (int)lround(volpin_mv() / full_mv * 127.0);
        return code < 0 ? 0 : code > 127 ? 127 : code;
}

/* Table 7-32; returns -1000 for mute. */
static double volpin_gain_db(int code)
{
        if (code >= 127)
                return -1000;
        if (code <= 90)
                return 18.0 - 0.5 * code;
        return -27.0 - (code - 90);
}

static double reg_vol_db(uint8_t v)
{
        return (double)(int8_t)v * 0.5;
}

/* Digital gain applied to channel ch (0 = left) as programmed; -1000 = muted / off. */
static double dac_gain_db(int ch)
{
        uint8_t r64 = P0(64);
        bool muted = ch ? (r64 & 0x04) : (r64 & 0x08);
        bool on = ch ? (P0(63) & 0x40) : (P0(63) & 0x80);
        if (!on || muted)
                return -1000;
        if (P0(116) & 0x80)
                return volpin_gain_db(volpin_code());
        int which = ch;
        if ((r64 & 3) == 1) which = 1;          /* left follows right */
        if ((r64 & 3) == 2) which = 0;          /* right follows left */
        return reg_vol_db(P0(65 + which));
}

static uint64_t dac_clock_ready_ns(void)
{
        if (!S.ndac_pwr || !S.mdac_pwr)
                return NONE;
        if ((P0(4) & 3) == 3) {
                if (!S.pll_pwr)
                        return NONE;
                bool known;
                if (pin_clock_hz((P0(4) >> 2) & 3, &known) <= 0 && known)
                        return NONE;
                return S.t_pll + T_PLL_LOCK_NS;
        }
        bool known;
        double f = pin_clock_hz(P0(4) & 3, &known);
        if (known && f <= 0)
                return NONE;
        return 0;
}

static double current_fs(void)
{
        struct tree t;
        compute_tree(&t);
        if (t.fs > 0)
                return t.fs;
        double w = measured_wclk_hz();
        return w > 0 ? w : 48000;
}

static void update_volume_ramp(uint64_t now)
{
        unsigned mode = P0(63) & 3;
        double fs = current_fs();
        for (int ch = 0; ch < 2; ch++) {
                double g = dac_gain_db(ch);
                double tgt = g < -100 ? -64.0 : g;
                if (tgt == S.vol_target_db[ch])
                        continue;
                double steps = fabs(tgt - S.vol_target_db[ch]) / 0.125;   /* 7.3.10.2: 0.125 dB per sample */
                double per = mode == 2 ? 0 : mode == 1 ? 2 : 1;
                uint64_t base = S.vol_settle[ch] > now && S.vol_settle[ch] != NONE ? S.vol_settle[ch] : now;
                S.vol_settle[ch] = base + (uint64_t)(steps * per / fs * 1e9);
                S.vol_target_db[ch] = tgt;
        }
}

static void update_gate(uint64_t now)
{
        uint8_t r63 = P0(63), r64 = P0(64);
        int pl = (r63 >> 4) & 3, pr = (r63 >> 2) & 3;
        bool pinmute = (P0(116) & 0x80) && volpin_code() >= 127;
        bool lon = (r63 & 0x80) && pl && !(r64 & 0x08) && !pinmute;
        bool ron = (r63 & 0x40) && pr && !(r64 & 0x04) && !pinmute;
        uint64_t clk = dac_clock_ready_ns();

        S.gate_bits = (uint8_t)((lon ? 1 : 0) | (ron ? 2 : 0) | (pl << 2) | (pr << 4));
        S.gate_l_from = (!lon || clk == NONE) ? NONE : (clk > S.t_dacl ? clk : S.t_dacl);
        S.gate_r_from = (!ron || clk == NONE) ? NONE : (clk > S.t_dacr ? clk : S.t_dacr);
        update_volume_ramp(now);
}

static bool dac_flag(int ch, uint64_t now)
{
        bool pwr = ch ? S.dacr_pwr : S.dacl_pwr;
        uint64_t t_on = ch ? S.t_dacr : S.t_dacl;
        uint64_t off_until = ch ? S.dacr_off_until : S.dacl_off_until;
        if (!pwr)
                return off_until != NONE && now < off_until;
        uint64_t clk = dac_clock_ready_ns();
        return clk != NONE && now >= (clk > t_on ? clk : t_on);
}

static uint64_t driver_ready(uint64_t t_on)
{
        double us = hp_on_time_us[(P1(33) >> 3) & 15];
        if (us < 0) {
                violation("hp-poweron-reserved", "page 1 / register 33 D6-D3 = reserved value (Table 7-149)");
                us = 0;
        }
        uint64_t d = timer_ns(us * 1000.0);
        return d == NONE ? NONE : t_on + d;
}

/* ------------------------------------------------------------------ pins driven by the codec */
static int int_level(int n, uint64_t now)
{
        if (!S.intr[n].active)
                return 0;
        uint64_t pulse = timer_ns((double)INT_PULSE_NS), period = timer_ns((double)INT_PERIOD_NS);
        if (pulse == NONE || period == NONE || !period)
                return 0;
        uint64_t dt = now - S.intr[n].t0;
        if (!S.intr[n].repeat) {
                if (dt >= pulse) {
                        S.intr[n].active = false;
                        return 0;
                }
                return 1;
        }
        return (dt % period) < pulse;
}

static void drive(int gpio, int *cur, int want)
{
        if (gpio < 0 || *cur == want)
                return;
        *cur = want;
        sim_pin_drive(gpio, want);
}

static void update_pins(uint64_t now)
{
        int g = -1, d = -1;
        if (!S.in_reset) {
                switch ((P0(51) >> 2) & 15) {
                case 3: g = P0(51) & 1; break;                          /* general-purpose output */
                case 4: g = 0;                                          /* CLKOUT: not generated */
                        advisory("gpio1-clkout", "GPIO1 programmed as CLKOUT; the model does not generate it");
                        break;
                case 5: g = int_level(0, now); break;                   /* INT1 */
                case 6: g = int_level(1, now); break;                   /* INT2 */
                case 7: case 8: case 9: case 10: case 11:
                        advisory("gpio1-clock-out", "GPIO1 programmed as a clock / data output (mode %u); not modelled",
                                 (P0(51) >> 2) & 15);
                        break;
                default: break;                                         /* disabled or input */
                }
                switch ((P0(53) >> 1) & 7) {
                case 1: d = 0; break;   /* primary DOUT: ADC not modelled, data = 0 */
                case 2: d = P0(53) & 1; break;
                case 3: d = 0; break;
                case 4: d = int_level(0, now); break;
                case 5: d = int_level(1, now); break;
                default: break;
                }
        }
        drive(S.g_gpio1, &S.gpio1_drive, g);
        drive(S.g_dout, &S.dout_drive, d);
}

static void raise_event(uint8_t int_ctrl_bit, uint64_t now)
{
        for (int n = 0; n < 2; n++) {
                uint8_t ctrl = P0(48 + n);
                if (ctrl & int_ctrl_bit) {
                        S.intr[n].active = true;
                        S.intr[n].repeat = ctrl & 1;
                        S.intr[n].t0 = now;
                        if (S.r[3][16] & 0x80)
                                check_timer_clock(n ? "INT2 pulse generation" : "INT1 pulse generation");
                }
        }
        update_pins(now);
}

/* ------------------------------------------------------------------ reset */
static void load_defaults(void)
{
        memset(S.r, 0, sizeof(S.r));
        for (int i = 0; i < AIC_NPAGES; i++)
                memcpy(S.r[aic_page_ids[i]], aic_reset[i], 128);
        S.page = 0;
        S.ptr = 0;
        S.last_w_page = S.last_w_reg = -1;
        S.d_msb_pending = false;
        S.pll_d = 0;
        S.pll_pwr = S.ndac_pwr = S.mdac_pwr = S.dacl_pwr = S.dacr_pwr = S.hpl_pwr = S.hpr_pwr = S.spk_pwr = false;
        S.t_pll = S.t_dacl = S.t_dacr = S.t_hpl = S.t_hpr = S.t_spk = 0;
        S.hpl_ready = S.hpr_ready = S.spk_ready = NONE;
        S.dacl_off_until = S.dacr_off_until = NONE;
        S.sticky44 = 0;
        S.spk_tripped = false;
        S.hs_reported = 0;
        S.hs_pending = -1;
        S.intr[0].active = S.intr[1].active = false;
        S.vol_target_db[0] = S.vol_target_db[1] = -64.0;
        S.vol_settle[0] = S.vol_settle[1] = 0;
        S.gate_bits = 0;
        S.gate_l_from = S.gate_r_from = NONE;
}

static void update_iface_cfg(void);

static void software_reset(uint64_t now)
{
        load_defaults();
        S.access_ok_ns = now + T_INIT_NS;
        update_iface_cfg();
        update_pins(now);
        sim_log(COMP, "software reset at %.3f ms", ms_of(now));
}

static void on_reset_pin(void *ctx, int gpio, int level, uint64_t t)
{
        (void)ctx; (void)gpio;
        if (!level) {
                if (!S.in_reset) {
                        S.in_reset = true;
                        S.t_reset_fall = t;
                        load_defaults();
                        update_pins(t);
                        reglog_line("%14.6f ms  RESET low", ms_of(t));
                }
                return;
        }
        if (!S.in_reset)
                return;
        S.in_reset = false;
        if (t - S.t_reset_fall < T_RESET_LOW_MIN_NS)
                violation("reset-pulse", "RESET low for only %llu ns; SLAS667C 7.3.2 requires at least 10 ns",
                          (unsigned long long)(t - S.t_reset_fall));
        S.reset_seen = true;
        S.access_ok_ns = t + T_INIT_NS;
        load_defaults();
        update_iface_cfg();
        update_pins(t);
        reglog_line("%14.6f ms  RESET high (was low %.3f ms)", ms_of(t), ms_of(t - S.t_reset_fall));
        sim_log(COMP, "RESET released at %.3f ms", ms_of(t));
}

/* ------------------------------------------------------------------ audio interface decode */
static void wav_header(FILE *f, uint32_t rate, uint32_t frames)
{
        uint8_t h[44];
        uint32_t data = frames * 4u;
        memcpy(h, "RIFF", 4);
        uint32_t v = 36u + data;
        memcpy(h + 4, &v, 4);
        memcpy(h + 8, "WAVEfmt ", 8);
        v = 16; memcpy(h + 16, &v, 4);
        uint16_t s = 1; memcpy(h + 20, &s, 2);         /* PCM */
        s = 2; memcpy(h + 22, &s, 2);                   /* stereo */
        memcpy(h + 24, &rate, 4);
        v = rate * 4u; memcpy(h + 28, &v, 4);
        s = 4; memcpy(h + 32, &s, 2);
        s = 16; memcpy(h + 34, &s, 2);
        memcpy(h + 36, "data", 4);
        memcpy(h + 40, &data, 4);
        fseek(f, 0, SEEK_SET);
        fwrite(h, 1, sizeof(h), f);
        fseek(f, 0, SEEK_END);
}

static void wav_open(struct wav *w, const char *name)
{
        char path[1024];
        w->name = name;
        w->frames = 0;
        snprintf(path, sizeof(path), "%s/%s", sim_out_dir(), name);
        w->f = fopen(path, "wb");
        if (!w->f) {
                sim_log(COMP, "cannot create %s", path);
                return;
        }
        wav_header(w->f, 48000, 0);
}

static int16_t route(int sel, int16_t l, int16_t r, bool right_ch)
{
        switch (sel) {
        case 1: return right_ch ? r : l;
        case 2: return right_ch ? l : r;
        case 3: return (int16_t)(((int32_t)l + r) / 2);
        default: return 0;
        }
}

static void flush_ring(void)
{
        static int16_t raw[RING_FRAMES * 2], dac[RING_FRAMES * 2];
        unsigned nd = 0;
        for (unsigned i = 0; i < S.ring_n; i++) {
                const struct frame *f = &S.ring[i];
                raw[2 * i] = f->l;
                raw[2 * i + 1] = f->r;
                if (f->flags & 3) {
                        dac[2 * nd] = (f->flags & 1) ? route((f->flags >> 2) & 3, f->l, f->r, false) : 0;
                        dac[2 * nd + 1] = (f->flags & 2) ? route((f->flags >> 4) & 3, f->l, f->r, true) : 0;
                        nd++;
                }
        }
        if (S.wav_raw.f && S.ring_n) {
                fwrite(raw, 4, S.ring_n, S.wav_raw.f);
                S.wav_raw.frames += S.ring_n;
        }
        if (S.wav_dac.f && nd) {
                fwrite(dac, 4, nd, S.wav_dac.f);
                S.wav_dac.frames += nd;
        }
        S.ring_n = 0;
}

static void push_frame(int16_t l, int16_t r, bool bad, uint64_t t)
{
        uint8_t fl = S.gate_bits;
        if (S.gate_l_from == NONE || t < S.gate_l_from)
                fl &= (uint8_t)~1u;
        if (S.gate_r_from == NONE || t < S.gate_r_from)
                fl &= (uint8_t)~2u;
        S.frames++;
        if (bad)
                S.frames_bad++;
        if (fl & 3) {
                S.frames_gated++;
                int32_t al = l < 0 ? -(int32_t)l : l, ar = r < 0 ? -(int32_t)r : r;
                if (al > S.peak_l) S.peak_l = al;
                if (ar > S.peak_r) S.peak_r = ar;
        } else if ((P0(63) & 0xc0) && !S.in_reset) {
                S.frames_while_dac_unready++;
        }
        struct frame *f = &S.ring[S.ring_n++];
        f->l = l;
        f->r = r;
        f->flags = fl;
        if (S.ring_n == RING_FRAMES)
                flush_ring();
}

static void end_half(uint64_t t)
{
        if (!S.half_valid)
                return;
        int n = S.bitcnt;
        bool bad = S.fmt == FMT_RJF ? n < S.wlen : n < S.idx_base + S.wlen;
        if (!S.nominal_bits && !bad)
                S.nominal_bits = n;
        else if (n != S.nominal_bits)
                bad = true;
        if (bad)
                S.halves_bad++;
        uint32_t word = S.word;
        if (S.fmt == FMT_RJF)
                word = n >= S.wlen ? (uint32_t)((S.sr & ((1ull << S.wlen) - 1)) << (32 - S.wlen)) : 0;
        bool left = S.fmt == FMT_I2S ? S.half_w == 0 : S.half_w == 1;
        int16_t s = (int16_t)(word >> 16);
        if (left) {
                S.cur_l = s;
                S.cur_l_bad = bad;
                S.have_left = true;
        } else {
                if (S.have_left)
                        push_frame(S.cur_l, s, bad || S.cur_l_bad, t);
                S.have_left = false;
        }
}

static void end_dsp_frame(uint64_t t)
{
        int n = S.bitcnt;
        bool bad = n < S.offset + 2 * S.wlen;
        if (!S.nominal_bits && !bad)
                S.nominal_bits = n;
        else if (n != S.nominal_bits)
                bad = true;
        if (bad)
                S.halves_bad++;
        push_frame((int16_t)(S.word >> 16), (int16_t)(S.word_r >> 16), bad, t);
}

static void sample_edge(uint64_t t)
{
        if (S.t_din != NONE) {
                uint64_t d = t - S.t_din;
                if (d < S.min_din_setup) S.min_din_setup = d;
        }
        if (S.t_wclk != NONE) {
                uint64_t d = t - S.t_wclk;
                if (d < S.min_wclk_setup) S.min_wclk_setup = d;
        }
        S.t_sample = t;
        int w = S.wclk_lvl, d = S.din_lvl;

        if (S.fmt != FMT_DSP) {
                if (w != S.last_w) {
                        if (S.last_w >= 0)
                                end_half(t);
                        S.half_valid = S.last_w >= 0;
                        S.half_w = w;
                        S.last_w = w;
                        S.bitcnt = 0;
                        S.word = 0;
                        S.sr = 0;
                }
                int idx = S.bitcnt - S.idx_base;
                if ((unsigned)idx < (unsigned)S.wlen)
                        S.word |= (uint32_t)d << (31 - idx);
                S.sr = (S.sr << 1) | (uint64_t)d;
                S.bitcnt++;
                return;
        }
        /* DSP: frame starts at the sampling edge that first sees WCLK high (approximate, see header). */
        if (w && S.last_w == 0) {
                if (S.dsp_active)
                        end_dsp_frame(t);
                S.dsp_active = true;
                S.bitcnt = 0;
                S.word = S.word_r = 0;
        }
        S.last_w = w;
        if (S.dsp_active) {
                int idx = S.bitcnt - S.offset;
                if ((unsigned)idx < (unsigned)S.wlen)
                        S.word |= (uint32_t)d << (31 - idx);
                else if ((unsigned)(idx - S.wlen) < (unsigned)S.wlen)
                        S.word_r |= (uint32_t)d << (31 - (idx - S.wlen));
                S.bitcnt++;
        }
}

static void on_bclk(void *ctx, int gpio, int level, uint64_t t)
{
        (void)ctx; (void)gpio;
        S.bclk_lvl = level;
        if (level) {
                if (S.t_bclk_fall != NONE) {
                        uint64_t lo = t - S.t_bclk_fall;
                        if (lo < S.min_bclk_low) S.min_bclk_low = lo;
                }
                if (S.t_bclk_rise != NONE) {
                        uint64_t per = t - S.t_bclk_rise;
                        if (per < 20000) {      /* ignore stalls */
                                S.bclk_per_sum += per;
                                S.bclk_per_n++;
                                if (per < S.bclk_per_min) S.bclk_per_min = per;
                                if (per > S.bclk_per_max) S.bclk_per_max = per;
                        }
                }
                S.t_bclk_rise = t;
        } else {
                if (S.t_bclk_rise != NONE) {
                        uint64_t hi = t - S.t_bclk_rise;
                        if (hi < S.min_bclk_high) S.min_bclk_high = hi;
                }
                S.t_bclk_fall = t;
        }
        if (level == S.sample_level)
                sample_edge(t);
}

static void on_wclk(void *ctx, int gpio, int level, uint64_t t)
{
        (void)ctx; (void)gpio;
        if (S.t_sample != NONE) {
                uint64_t d = t - S.t_sample;
                if (d < S.min_wclk_hold) S.min_wclk_hold = d;
        }
        S.t_wclk = t;
        S.wclk_lvl = level;
        if (level) {
                if (S.t_wclk_rise != NONE) {
                        uint64_t per = t - S.t_wclk_rise;
                        if (per < 1000000) {    /* ignore stalls (fs < 1 kHz) */
                                S.wclk_per_sum += per;
                                S.wclk_per_n++;
                                if (per < S.wclk_per_min) S.wclk_per_min = per;
                                if (per > S.wclk_per_max) S.wclk_per_max = per;
                        }
                }
                S.t_wclk_rise = t;
        }
}

static void on_din(void *ctx, int gpio, int level, uint64_t t)
{
        (void)ctx; (void)gpio;
        if (S.t_sample != NONE) {
                uint64_t d = t - S.t_sample;
                if (d < S.min_din_hold) S.min_din_hold = d;
        }
        S.t_din = t;
        S.din_lvl = level;
}

static void update_iface_cfg(void)
{
        static const int wl[4] = { 16, 20, 24, 32 };
        uint8_t r27 = P0(27);
        int fmt = r27 >> 6, wlen = wl[(r27 >> 4) & 3], off = P0(28), inv = (P0(29) >> 3) & 1;
        /* I2S / LJF / RJF: data valid on the BCLK rising edge; DSP: on the falling edge (7.3.13.1);
         * page 0 / register 29 D3 inverts BCLK. */
        int sl = fmt == FMT_DSP ? inv : !inv;
        int base = (fmt == FMT_I2S ? 1 : 0) + (fmt == FMT_RJF ? 0 : off);
        if (fmt != S.fmt || wlen != S.wlen || off != S.offset || sl != S.sample_level || base != S.idx_base) {
                S.fmt = fmt;
                S.wlen = wlen;
                S.offset = off;
                S.sample_level = sl;
                S.idx_base = base;
                S.last_w = -1;          /* resynchronise on the next WCLK edge */
                S.have_left = false;
                S.dsp_active = false;
                S.nominal_bits = 0;
        }
        S.bclk_out = r27 & 8;
        S.wclk_out = r27 & 4;
}

/* ------------------------------------------------------------------ register write side effects */
static void check_reserved_bits(unsigned page, unsigned reg, uint8_t v)
{
        struct rule { uint8_t page, reg, mask, val; const char *what; };
        static const struct rule rules[] = {
                { 0, 1, 0xfe, 0x00, "D7-D1 reserved, write only zeros (Table 7-47)" },
                { 0, 4, 0xf0, 0x00, "D7-D4 reserved, write only zeros (Table 7-50)" },
                { 0, 6, 0xc0, 0x00, "D7-D6 reserved, write only zeros (Table 7-52)" },
                { 0, 7, 0xc0, 0x00, "D7-D6 reserved, write only zeros (Table 7-53)" },
                { 0, 13, 0xfc, 0x00, "D7-D2 reserved (Table 7-58)" },
                { 0, 16, 0xf0, 0x00, "D7-D4 reserved, do not write (Table 7-61)" },
                { 0, 25, 0xf8, 0x00, "D7-D3 reserved (Table 7-69)" },
                { 0, 27, 0x02, 0x00, "D1 reserved (Table 7-71)" },
                { 0, 29, 0xc0, 0x00, "D7-D6 reserved (Table 7-73)" },
                { 0, 32, 0x10, 0x00, "D4 reserved (Table 7-76)" },
                { 0, 34, 0xdf, 0x00, "D7-D6 / D4-D0 reserved (Table 7-78)" },
                { 0, 53, 0xe0, 0x00, "D7-D5 reserved (Table 7-94)" },
                { 0, 54, 0xf8, 0x00, "D7-D3 reserved (Table 7-95)" },
                { 0, 60, 0xe0, 0x00, "D7-D5 reserved, write only default (Table 7-101)" },
                { 0, 64, 0xf0, 0x00, "D7-D4 reserved, write only zeros (Table 7-105)" },
                { 0, 71, 0x40, 0x00, "D6 reserved (Table 7-112)" },
                { 0, 116, 0x08, 0x00, "D3 reserved, write only reset value (Table 7-141)" },
                { 0, 117, 0x80, 0x00, "D7 reserved, write only zero (Table 7-142)" },
                { 1, 30, 0xfc, 0x00, "D7-D2 reserved (Table 7-146)" },
                { 1, 31, 0x24, 0x04, "D5 must be 0 and D2 must be 1 (Table 7-147)" },
                { 1, 32, 0x3e, 0x06, "D5-D1 reserved, write only the reset value 00011 (Table 7-148)" },
                { 1, 33, 0x01, 0x00, "D0 = 1 reserved (Table 7-149)" },
                { 1, 34, 0x8f, 0x00, "D7 / D3-D0 reserved (Table 7-150)" },
                { 1, 40, 0x82, 0x02, "D7 must be 0, D1 reserved (reset 1) (Table 7-156)" },
                { 1, 41, 0x82, 0x02, "D7 must be 0, D1 'write only 1' (Table 7-157)" },
                { 1, 42, 0xe2, 0x00, "D7-D5 / D1 reserved, write only zeros (Table 7-158)" },
                { 1, 44, 0x01, 0x00, "D0 reserved, write only zero (Table 7-160)" },
                { 1, 46, 0x74, 0x00, "D6-D4 / D2 reserved, write only zeros (Table 7-162)" },
                { 1, 48, 0x03, 0x00, "D1-D0 reserved (Table 7-164)" },
                { 1, 49, 0x0f, 0x00, "D3-D0 reserved (Table 7-165)" },
                { 1, 50, 0x1e, 0x00, "D4-D1 reserved (Table 7-166)" },
        };
        for (size_t i = 0; i < sizeof(rules) / sizeof(rules[0]); i++) {
                const struct rule *r = &rules[i];
                if (r->page == page && r->reg == reg && (v & r->mask) != r->val) {
                        char key[40];
                        snprintf(key, sizeof(key), "reserved-bits-p%u-r%u", page, reg);
                        violation(key, "write 0x%02x to page %u / register %u (%s): %s", v, page, reg,
                                  reg_name(page, reg), r->what);
                }
        }
        /* Value-range rules ("do not write these sequences") */
        if (page == 0 && reg == 63 && (v & 3) == 3)
                violation("p0r63-softstep", "page 0 / register 63 D1-D0 = 11 is reserved (Table 7-104)");
        if (page == 0 && (reg == 65 || reg == 66) && ((v >= 0x31 && v <= 0x7f) || v == 0x80))
                violation("dac-vol-range", "page 0 / register %u = 0x%02x: reserved DAC volume code (Table 7-106/107)",
                          reg, v);
        if (page == 0 && reg == 116 && ((v >> 4) & 3) == 3)
                violation("p0r116-hyst", "page 0 / register 116 D5-D4 = 11 is reserved (Table 7-141)");
        if (page == 0 && reg == 67 && ((v >> 2) & 7) >= 6)
                violation("p0r67-debounce", "page 0 / register 67 D4-D2 = 11x is reserved (Table 7-108)");
        if (page == 1 && (reg == 35) && (((v >> 6) & 3) == 3 || ((v >> 2) & 3) == 3))
                violation("p1r35-route", "page 1 / register 35 = 0x%02x uses a reserved routing code (Table 7-151)", v);
        if (page == 1 && (reg == 40 || reg == 41) && ((v >> 3) & 15) > 9)
                violation("hp-pga-range", "page 1 / register %u = 0x%02x: HP PGA code > 9 dB is reserved (Table 7-156)",
                          reg, v);
        if (page == 1 && reg == 33 && ((v >> 3) & 15) >= 12)
                violation("hp-poweron-reserved", "page 1 / register 33 D6-D3 >= 1100 is reserved (Table 7-149)");
        if (page == 1 && reg == 44 && ((v >> 3) & 3) == 2)
                violation("p1r44-dac-perf", "page 1 / register 44 D4-D3 = 10 is reserved (Table 7-160)");
}

static void hp_cm_check(uint8_t v)
{
        static const double cm[4] = { 1.35, 1.5, 1.65, 1.8 };
        double c = cm[(v >> 3) & 3];
        if (c > S.avdd / 2 + 1e-6)
                violation("hp-cm", "headphone output common mode %.2f V (page 1 / register 31 D4-D3) > AVDD/2 = %.3f V; "
                          "SLAS667C 7.3.10.12.1: 'Set the common-mode voltage to <= AVDD / 2'", c, S.avdd / 2);
}

static void pll_power_edge(bool on, uint64_t now)
{
        if (on == S.pll_pwr)
                return;
        S.pll_pwr = on;
        if (on) {
                struct tree t;
                S.t_pll = now;
                compute_tree(&t);
                check_pll(&t, "PLL power-up");
        } else if ((P0(4) & 3) == 3 && (S.ndac_pwr || S.mdac_pwr || dac_flag(0, now) || dac_flag(1, now))) {
                violation("seq-pll-last", "PLL powered down while dividers / DAC still run from PLL_CLK. SLAS667C "
                          "7.3.11.1: the PLL must be powered down last");
        }
}

static void dac_power_edge(int ch, bool on, uint64_t now)
{
        bool *pwr = ch ? &S.dacr_pwr : &S.dacl_pwr;
        uint64_t *t_on = ch ? &S.t_dacr : &S.t_dacl;
        uint64_t *off_until = ch ? &S.dacr_off_until : &S.dacl_off_until;
        if (on == *pwr)
                return;
        bool was_up = dac_flag(ch, now);
        *pwr = on;
        if (on) {
                *t_on = now;
                *off_until = NONE;
                S.dac_ever_on = true;
                check_clock_tree(ch ? "right DAC power-up" : "left DAC power-up", now);
        } else if (was_up) {
                /* Power-down sequence: the volume soft-steps to mute before the flag clears (7.3.10.2). */
                double fs = current_fs();
                unsigned mode = P0(63) & 3;
                double per = mode == 2 ? 0 : mode == 1 ? 2 : 1;
                *off_until = now + (uint64_t)((S.vol_target_db[ch] + 64.0) / 0.125 * per / fs * 1e9);
        } else {
                *off_until = NONE;
        }
}

static void divider_power_edge(bool *pwr, bool on, const char *name, uint64_t now)
{
        if (on == *pwr)
                return;
        if (!on && (dac_flag(0, now) || dac_flag(1, now)))
                violation("seq-divider-down", "%s divider powered down while a DAC power-up flag (page 0 / register 37 D7 / "
                          "D3) still shows the DAC powered. SLAS667C 7.3.11: during the DAC shutdown sequence the NDAC and "
                          "MDAC dividers must not be powered down", name);
        *pwr = on;
}

/* ------------------------------------------------------------------ class-D speaker load and overcurrent */
/* Board load on SPKP / SPKM: J5 / J6 carry two Same Sky CMS-181325-078L100 in parallel, 8 ohm +/-15 % each
 * (8 x 0.85 / 2), so 3.4 ohm at worst. The class-D minimum is 4 ohm
 * (SLAS667C 5.3); full scale at 6 dB gain is 2.3 Vrms (SLAS667C 5.5) = 3.25 V peak, clipped at the SPKVDD rail
 * (3.3 V on this board). The check: worst-case peak current with the programmed gain and analog volume must
 * not exceed what full scale draws from the 4 ohm minimum (3.25 V / 4 ohm = 0.81 A). */
#define SPK_LOAD_OHM_MIN   3.4
#define SPK_RL_MIN_OHM     4.0
#define SPK_FS_PEAK_V_6DB  (2.3 * 1.41421356)
#define SPK_RAIL_V         3.3

static void spk_load_check(void)
{
        if (!S.spk_pwr || !(P1(38) & 0x80) || !(P1(42) & 0x04))
                return;
        double att_db = 0.5 * (P1(38) & 0x7f);          /* Table 7-38: 0.5 dB steps (larger codes attenuate more) */
        double gain_db = 6.0 * (1 + ((P1(42) >> 3) & 3));
        double vpk = SPK_FS_PEAK_V_6DB * pow(10.0, (gain_db - 6.0 - att_db) / 20.0);
        if (vpk > SPK_RAIL_V)
                vpk = SPK_RAIL_V;
        double ipk = vpk / SPK_LOAD_OHM_MIN;
        if (ipk > S.spk_peak_a_max) {
                S.spk_peak_a_max = ipk;
                S.spk_peak_r38 = P1(38);
                S.spk_peak_r42 = P1(42);
        }
}

static void spk_trip(uint64_t now, const char *why)
{
        if (S.spk_tripped)
                return;
        S.spk_tripped = true;
        S.spk_trips++;
        S.sticky44 |= 0x80;                             /* page 0 / reg 44 D7: short at HPL / class-D (Table 7-85) */
        reglog_line("%14.6f ms  class-D overcurrent: output stage latched off (%s)", ms_of(now), why);
}

static void reg_write(unsigned page, unsigned reg, uint8_t val, uint64_t now)
{
        int pi = page_index(page);
        reglog_line("%14.6f ms  W  P%-3u R%-3u (0x%02x) <- 0x%02x  %s", ms_of(now), page, reg, reg, val,
                    reg_name(page, reg));

        if (reg == 0) {
                if (page_index(val) < 0)
                        violation("reserved-page", "page %u selected; SLAS667C 7.4.1: 'Pages 0, 1, 3, 4-5, 8-9, 12-13 are "
                                  "available for use. All other pages and registers are reserved. Do not read from or "
                                  "write to reserved pages'", val);
                S.page = val;
                return;
        }
        bool prev_r7 = S.last_w_page == 0 && S.last_w_reg == 7;
        S.last_w_page = (int)page;
        S.last_w_reg = (int)reg;
        if (S.d_msb_pending && !(page == 0 && reg == 8)) {
                violation("pll-d-order", "page 0 / register 7 (PLL D MSB) was not followed immediately by register 8; "
                          "SLAS667C Table 7-53 / 7.3.11.1: D only takes effect when register 8 is written right after 7");
                S.d_msb_pending = false;
        }
        if (pi < 0) {
                char key[40];
                snprintf(key, sizeof(key), "reserved-page-w-%u", page);
                violation(key, "write to reserved page %u register %u (7.4.1)", page, reg);
                S.r[page][reg] = val;
                return;
        }
        if (reg > 127) {
                violation("reg-addr", "register address %u > 127 on page %u (each page holds 128 registers, 7.4.1)",
                          reg, page);
                return;
        }
        uint8_t rv = aic_resvreg[pi][reg];
        if (rv == 2 || (rv == 1 && val != aic_reset[pi][reg])) {
                char key[40];
                snprintf(key, sizeof(key), "reserved-reg-p%u-r%u", page, reg);
                violation(key, "write 0x%02x to reserved page %u / register %u (%s); 7.4.1: do not write reserved "
                          "registers%s", val, page, reg, reg_name(page, reg),
                          rv == 1 ? " other than their reset value" : "");
        }
        if (page <= 1)
                check_reserved_bits(page, reg, val);
        if ((page == 8 || page == 9) && reg >= 2 && (S.dacl_pwr || S.dacr_pwr) && !(S.r[8][1] & 0x04))
                violation("coef-while-dac-on", "DAC coefficient page %u register %u written while the DAC is powered and "
                          "adaptive filtering is off; SLAS667C 7.3.10.8: 'All digital filtering for the DAC signal path "
                          "must be loaded into the RAM before the DAC is powered on'", page, reg);

        uint8_t ro = aic_romask[pi][reg];
        uint8_t old = S.r[page][reg];
        S.r[page][reg] = (uint8_t)((old & ro) | (val & ~ro));

        if (page == 0) {
                switch (reg) {
                case 1:
                        S.r[0][1] = 0;  /* self-clearing */
                        if (val & 1)
                                software_reset(now);
                        return;
                case 4:
                        check_power_order();
                        break;
                case 5:
                        pll_power_edge(val & 0x80, now);
                        check_power_order();
                        break;
                case 7:
                        S.d_msb_pending = true;
                        break;
                case 8:
                        S.d_msb_pending = false;
                        S.pll_d = (uint16_t)(((P0(7) & 0x3fu) << 8) | P0(8));
                        if (!prev_r7)
                                advisory("pll-d-lsb-alone", "page 0 / register 8 written without register 7 immediately "
                                         "before it (D = %u latched)", S.pll_d);
                        if (S.pll_pwr) {
                                struct tree t;
                                compute_tree(&t);
                                check_pll(&t, "PLL D update");
                        }
                        break;
                case 11:
                        divider_power_edge(&S.ndac_pwr, val & 0x80, "NDAC", now);
                        check_power_order();
                        break;
                case 12:
                        divider_power_edge(&S.mdac_pwr, val & 0x80, "MDAC", now);
                        check_power_order();
                        break;
                case 27: case 28: case 29:
                        update_iface_cfg();
                        if ((S.bclk_out || S.wclk_out))
                                advisory("master-mode", "page 0 / register 27 = 0x%02x makes the codec drive %s%s%s; "
                                         "the model does not generate master clocks", P0(27), S.bclk_out ? "BCLK" : "",
                                         S.bclk_out && S.wclk_out ? " and " : "", S.wclk_out ? "WCLK" : "");
                        break;
                case 32:
                        if (val & 0x0d)
                                advisory("secondary-if", "page 0 / register 32 = 0x%02x selects secondary audio interface "
                                         "pins; the model decodes only the primary BCLK / WCLK / DIN", val);
                        break;
                case 51: case 53:
                        update_pins(now);
                        break;
                case 63:
                        dac_power_edge(0, val & 0x80, now);
                        dac_power_edge(1, val & 0x40, now);
                        break;
                case 67:
                        if ((val & 0x80) && S.hs_phys != S.hs_reported && S.hs_pending < 0) {
                                double db = hs_debounce_ms[(val >> 2) & 7];
                                S.hs_pending = S.hs_phys;
                                S.hs_due = now + timer_ns((db < 0 ? 16 : db) * 1e6);
                        }
                        if (val & 0x80)
                                check_timer_clock("Headset-detection debounce");
                        break;
                case 116:
                        if (val & 0x80)
                                violation("vol-pin-control",
                                          "page 0 / register 116 = 0x%02x sets D7 = 1: 'DAC volume control is controlled by "
                                          "pin' (Table 7-141, 7.3.10.3). The DAC digital volume now follows the voltage on "
                                          "VOL/MICDET, which on this board is net '%s' (headset microphone, fed from MICBIAS), "
                                          "and the programmed page 0 / registers 65-66 are ignored. With MICBIAS %s the pin "
                                          "reads %d mV (assumed) -> SAR code %d -> DAC digital gain %s (Table 7-32) "
                                          "whatever registers 65-66 say",
                                          val, S.vol_net[0] ? S.vol_net : "?",
                                          (P1(46) & 3) ? "powered" : "powered down (page 1 / register 46 D1-D0 = 00)",
                                          volpin_mv(), volpin_code(),
                                          volpin_code() >= 127 ? "mute" :
                                          volpin_code() <= 0 ? "+18.0 dB (maximum)" : "per pin voltage");
                        break;
                default:
                        break;
                }
        } else if (page == 1) {
                switch (reg) {
                case 31:
                        hp_cm_check(val);
                        if ((val & 0x80) && !S.hpl_pwr) { S.t_hpl = now; S.hpl_ready = driver_ready(now); }
                        if ((val & 0x40) && !S.hpr_pwr) { S.t_hpr = now; S.hpr_ready = driver_ready(now); }
                        S.hpl_pwr = val & 0x80;
                        S.hpr_pwr = val & 0x40;
                        if (val & 0xc0) {
                                check_timer_clock("HP driver power-up timing (page 1 / register 33)");
                                if (!(P1(35) & 0xc0) && !(P1(36) & 0x80) && (val & 0x80))
                                        advisory("hpl-no-source", "HPL powered but nothing routed to it (page 1 / "
                                                 "registers 35 / 36)");
                        }
                        break;
                case 32:
                        if ((val & 0x80) && !S.spk_pwr) {
                                S.t_spk = now;
                                uint64_t d = timer_ns(spk_wait_ms[(P1(34) >> 4) & 7] * 1e6);
                                S.spk_ready = d == NONE ? NONE : now + d;
                                check_timer_clock("Speaker power-up wait (page 1 / register 34)");
                                if (S.spk_tripped || S.spk_short_phys) {
                                        /* power-up edge = speaker power-stage reset: the latch clears, and trips
                                         * again at once if the fault is still there */
                                        S.spk_stage_resets += S.spk_tripped ? 1 : 0;
                                        S.spk_tripped = false;
                                        if (S.spk_short_phys) {
                                                spk_trip(now, "power-up into a standing fault");
                                                if (++S.spk_resets_into_fault > 3)
                                                        violation("spk-reset-repeat", "class-D power-stage reset %d "
                                                                  "times into a standing overcurrent (SLAS667C "
                                                                  "7.3.10.12.2: more than three is not recommended, "
                                                                  "overheating)", S.spk_resets_into_fault);
                                        } else {
                                                reglog_line("%14.6f ms  class-D power-stage reset: fault gone, "
                                                            "speaker back on", ms_of(now));
                                        }
                                }
                        }
                        S.spk_pwr = val & 0x80;
                        spk_load_check();
                        break;
                case 38: case 42:
                        spk_load_check();
                        break;
                default:
                        break;
                }
        }
        update_gate(now);
}

/* ------------------------------------------------------------------ register reads */
static uint8_t reg_read(unsigned page, unsigned reg, uint64_t now)
{
        if (reg == 0) {
                reglog_line("%14.6f ms  R  P%-3u R0   (0x00) -> 0x%02x  Page Control", ms_of(now), page, S.page);
                return S.page;
        }
        int pi = page_index(page);
        if (pi < 0 || reg > 127) {
                char key[40];
                snprintf(key, sizeof(key), "reserved-page-r-%u", page);
                violation(key, "read of reserved page %u register %u (7.4.1: do not read from reserved pages)", page, reg);
                return reg > 127 ? 0 : S.r[page][reg];
        }
        if (aic_resvreg[pi][reg] == 2) {
                char key[40];
                snprintf(key, sizeof(key), "reserved-reg-read-p%u-r%u", page, reg);
                violation(key, "read of reserved page %u / register %u (7.4.1: do not read from reserved registers)",
                          page, reg);
        }
        uint8_t v = S.r[page][reg];
        if (page == 0) {
                switch (reg) {
                case 3: v |= 0x02; break;                               /* no over-temperature */
                case 36: v = (uint8_t)(v & 0x1f); break;                /* ADC not modelled: powered down */
                case 37:
                        v = (uint8_t)((dac_flag(0, now) ? 0x80 : 0) | (dac_flag(1, now) ? 0x08 : 0) |
                                      (S.hpl_pwr && S.hpl_ready != NONE && now >= S.hpl_ready ? 0x20 : 0) |
                                      (S.hpr_pwr && S.hpr_ready != NONE && now >= S.hpr_ready ? 0x02 : 0) |
                                      (S.spk_pwr && S.spk_ready != NONE && now >= S.spk_ready ? 0x10 : 0));
                        break;
                case 38:
                        v = (uint8_t)((S.vol_settle[0] != NONE && now >= S.vol_settle[0] ? 0x10 : 0) |
                                      (S.vol_settle[1] != NONE && now >= S.vol_settle[1] ? 0x01 : 0));
                        break;
                case 39: v &= 0x15; break;                              /* no overflow */
                case 44:
                        v = S.sticky44;
                        S.sticky44 = 0;
                        S.intr[0].active = S.intr[1].active = false;
                        update_pins(now);
                        break;
                case 45: v = 0; S.intr[0].active = S.intr[1].active = false; update_pins(now); break;
                case 46:
                        v = (uint8_t)((P0(67) & 0x80) && S.hs_reported ? 0x10 : 0);
                        break;
                case 47: v = 0; break;
                case 51:
                        v = (uint8_t)((v & ~0x02) | (S.g_gpio1 >= 0 && sim_pin_level(S.g_gpio1) ? 0x02 : 0));
                        break;
                case 54:
                        v = (uint8_t)((v & ~0x01) | (S.g_din >= 0 && sim_pin_level(S.g_din) ? 1 : 0));
                        break;
                case 67:
                        v = (uint8_t)((v & 0x9f) | ((P0(67) & 0x80) ? (S.hs_reported == 2 ? 0x60 :
                                                                       S.hs_reported == 1 ? 0x20 : 0) : 0));
                        break;
                case 93: case 104: case 105: case 106: v = 0; break;
                case 117: v = (uint8_t)volpin_code(); break;
                default: break;
                }
        } else if (page == 1) {
                switch (reg) {
                case 31: v &= 0xfe; break;                              /* no headphone short circuit */
                case 32: v = (uint8_t)((v & 0xfe) | (S.spk_pwr && S.spk_tripped ? 1 : 0)); break;
                case 40: v = (uint8_t)((v & 0xfe) | (S.hpl_pwr && S.hpl_ready != NONE && now >= S.hpl_ready)); break;
                case 41: v = (uint8_t)((v & 0xfe) | (S.hpr_pwr && S.hpr_ready != NONE && now >= S.hpr_ready)); break;
                case 42: v = (uint8_t)((v & 0xfe) | (S.spk_pwr && S.spk_ready != NONE && now >= S.spk_ready)); break;
                default: break;
                }
        }
        reglog_line("%14.6f ms  R  P%-3u R%-3u (0x%02x) -> 0x%02x  %s", ms_of(now), page, reg, reg, v,
                    reg_name(page, reg));
        return v;
}

/* ------------------------------------------------------------------ I2C target */
static bool access_ok(const char *what)
{
        uint64_t now = sim_now_ns();
        if (S.in_reset) {
                violation("i2c-in-reset", "I2C %s at %.3f ms while RESET is low (codec held in reset, 7.3.2): NACK",
                          what, ms_of(now));
                return false;
        }
        if (!S.reset_seen)
                violation("no-reset", "I2C %s at %.3f ms but RESET was never low since power-up; SLAS667C 7.3.2: RESET "
                          "must be pulled low for at least 10 ns to initialise the device", what, ms_of(now));
        if (now < S.access_ok_ns) {
                violation("i2c-during-init", "I2C %s %.3f ms after reset; the codec initialises for up to 1 ms after "
                          "reset (SLAS667C 7.3.3): NACK", what, ms_of(now - (S.access_ok_ns - T_INIT_NS)));
                return false;
        }
        return true;
}

static int i2c_write(void *ctx, const uint8_t *buf, size_t len, bool stop)
{
        (void)ctx; (void)stop;
        if (!access_ok("write"))
                return 0;
        if (!len)
                return 0;
        uint64_t now = sim_now_ns();
        S.ptr = buf[0];
        for (size_t i = 1; i < len; i++) {
                reg_write(S.page, S.ptr, buf[i], now);
                S.ptr = (uint8_t)((S.ptr + 1) & 0x7f);  /* auto-increment (7.3.13.3.1) */
                if (S.in_reset || now < S.access_ok_ns)   /* software reset inside a burst */
                        return (int)(i + 1);
        }
        return (int)len;
}

static int i2c_read(void *ctx, uint8_t *buf, size_t len, bool stop)
{
        (void)ctx; (void)stop;
        if (!access_ok("read"))
                return 0;
        uint64_t now = sim_now_ns();
        for (size_t i = 0; i < len; i++) {
                buf[i] = reg_read(S.page, S.ptr, now);
                S.ptr = (uint8_t)((S.ptr + 1) & 0x7f);
        }
        return (int)len;
}

/* ------------------------------------------------------------------ ticker */
static void ticker(void *ctx, uint64_t now)
{
        (void)ctx;
        if (S.t_mclk_poll == NONE || now - S.t_mclk_poll >= MS) {
                double old = S.mclk_hz;
                S.t_mclk_poll = now;
                refresh_mclk();
                double f = S.mclk_hz;
                if (fabs(f - old) > 1.0) {
                        if (f > MCLK_MAX_HZ)
                                violation("mclk-max", "MCLK %.3f MHz exceeds 50 MHz (5.3)", f / 1e6);
                        if ((S.dacl_pwr || S.dacr_pwr) && !S.in_reset)
                                check_clock_tree("MCLK change", now);
                        update_gate(now);
                }
        }
        if (S.hs_pending >= 0 && now >= S.hs_due) {
                S.hs_reported = S.hs_pending;
                S.hs_pending = -1;
                S.sticky44 |= 0x10;
                reglog_line("%14.6f ms  headset %s detected", ms_of(now),
                            S.hs_reported ? (S.hs_reported == 2 ? "with microphone" : "without microphone") : "removal");
                sim_log(COMP, "headset event: %d", S.hs_reported);
                raise_event(0x80, now);
        }
        if (S.intr[0].active || S.intr[1].active || S.gpio1_drive > 0 || S.dout_drive > 0)
                update_pins(now);
        if (S.ring_n >= RING_FRAMES / 2)
                flush_ring();
}

/* ------------------------------------------------------------------ public API */
void codec_aic3100_inject_headset(int inserted)
{
        sim_lock();
        uint64_t now = sim_now_ns();
        int st = inserted <= 0 ? 0 : inserted >= 2 ? 2 : 1;
        S.hs_phys = st;
        reglog_line("%14.6f ms  inject headset %d", ms_of(now), st);
        if (S.in_reset || !(P0(67) & 0x80)) {
                advisory("headset-detect-off", "headset plug event injected but headset detection is disabled (page 0 / "
                         "register 67 D7 = 0): no flag and no interrupt (INT1 control page 0 / register 48 = 0x%02x, "
                         "GPIO1 control register 51 = 0x%02x)", P0(48), P0(51));
        } else if (st != S.hs_reported) {
                double db = hs_debounce_ms[(P0(67) >> 2) & 7];
                S.hs_pending = st;
                S.hs_due = now + timer_ns((db < 0 ? 16 : db) * 1e6);
        }
        sim_unlock();
}

void codec_aic3100_inject_speaker_short(int on)
{
        sim_lock();
        uint64_t now = sim_now_ns();
        S.spk_short_phys = on != 0;
        reglog_line("%14.6f ms  inject speaker short %d", ms_of(now), on != 0);
        if (S.spk_short_phys && S.spk_pwr && !S.in_reset)
                spk_trip(now, "short injected while powered");
        sim_unlock();
}

void codec_aic3100_set_volpin_mv(int mv)
{
        sim_lock();
        S.volpin_mv = mv;
        update_gate(sim_now_ns());
        sim_unlock();
}

static int wire_pin(const char *name, bool required)
{
        int g = sim_wire(COMP, name);
        const char *net = sim_wire_net(COMP, name);
        if (g >= 0) {
                sim_log(COMP, "pin %-10s -> GPIO%d (net %s)", name, g, net ? net : "");
                return g;
        }
        const char *what = g == SIM_WIRE_LOW ? "tied low" : g == SIM_WIRE_HIGH ? "tied high" :
                           g == SIM_WIRE_OTHER ? "not on an RP2350 GPIO" : "not connected";
        sim_log(COMP, "pin %-10s -> %s (net %s)", name, what, net ? net : "");
        if (required) {
                char key[40];
                snprintf(key, sizeof(key), "wiring-%s", name);
                violation(key, "codec pin %s is %s (net '%s'); it must reach an RP2350 GPIO", name, what, net ? net : "");
        }
        return g;
}

void codec_aic3100_init(void)
{
        char path[1024];

        memset(&S, 0, sizeof(S));
        S.volpin_mv = -1;
        S.t_bclk_rise = S.t_bclk_fall = S.t_din = S.t_wclk = S.t_sample = S.t_wclk_rise = NONE;
        S.t_mclk_poll = NONE;
        S.min_bclk_high = S.min_bclk_low = S.min_din_setup = S.min_din_hold = NONE;
        S.min_wclk_setup = S.min_wclk_hold = NONE;
        S.bclk_per_min = S.wclk_per_min = NONE;
        S.gpio1_drive = S.dout_drive = -1;
        S.last_w = -1;
        S.fmt = -1;

        snprintf(path, sizeof(path), "%s/codec_regs.log", sim_out_dir());
        S.reglog = fopen(path, "w");
        reglog_line("# TLV320AIC3100 model (SLAS667C): register writes (W) and reads (R), time since start");

        S.g_sda = wire_pin("SDA", true);
        S.g_scl = wire_pin("SCL", true);
        S.g_mclk = wire_pin("MCLK", true);
        S.g_bclk = wire_pin("BCLK", true);
        S.g_wclk = wire_pin("WCLK", true);
        S.g_din = wire_pin("DIN", true);
        S.g_dout = wire_pin("DOUT", false);
        S.g_reset = wire_pin("RESET", true);
        S.g_gpio1 = wire_pin("GPIO1", false);
        (void)wire_pin("VOL/MICDET", false);

        S.avdd = volts_from_net(sim_wire_net(COMP, "AVDD"));
        S.iovdd = volts_from_net(sim_wire_net(COMP, "IOVDD"));
        if (S.avdd <= 0) {
                advisory("avdd-assumed", "AVDD voltage not found in the net name '%s'; assuming 3.3 V",
                         sim_wire_net(COMP, "AVDD"));
                S.avdd = 3.3;
        }
        if (S.iovdd <= 0)
                S.iovdd = 3.3;
        if (S.avdd < 2.7 || S.avdd > 3.6)
                violation("avdd-range", "AVDD net suggests %.2f V; 5.3 requires 2.7..3.6 V", S.avdd);
        {
                double dv = volts_from_net(sim_wire_net(COMP, "DVDD"));
                if (dv > 0 && (dv < 1.65 || dv > 1.95))
                        violation("dvdd-range", "DVDD net '%s' suggests %.2f V; 5.3 requires 1.65..1.95 V",
                                  sim_wire_net(COMP, "DVDD"), dv);
        }
        const char *vn = sim_wire_net(COMP, "VOL/MICDET");
        snprintf(S.vol_net, sizeof(S.vol_net), "%s", vn ? vn : "");

        load_defaults();
        update_iface_cfg();

        if (S.g_reset >= 0) {
                int lvl = sim_pin_level(S.g_reset);
                S.in_reset = !lvl;
                S.reset_seen = false;
                S.t_reset_fall = 0;
                sim_pin_watch(S.g_reset, on_reset_pin, NULL);
        } else {
                S.in_reset = S.g_reset == SIM_WIRE_LOW;
                S.reset_seen = false;
        }
        S.access_ok_ns = T_INIT_NS;

        if (S.g_bclk >= 0) {
                S.bclk_lvl = sim_pin_level(S.g_bclk);
                sim_pin_watch(S.g_bclk, on_bclk, NULL);
        }
        if (S.g_wclk >= 0) {
                S.wclk_lvl = sim_pin_level(S.g_wclk);
                sim_pin_watch(S.g_wclk, on_wclk, NULL);
        }
        if (S.g_din >= 0) {
                S.din_lvl = sim_pin_level(S.g_din);
                sim_pin_watch(S.g_din, on_din, NULL);
        }
        if (S.g_sda >= 0 && S.g_scl >= 0) {
                sim_i2c_target_t t = {
                        .addr = AIC_I2C_ADDR, .sda_gpio = S.g_sda, .scl_gpio = S.g_scl,
                        .write = i2c_write, .read = i2c_read, .ctx = NULL, .name = "TLV320AIC3100",
                };
                sim_i2c_add_target(&t);
        }
        wav_open(&S.wav_raw, "audio_raw.wav");
        wav_open(&S.wav_dac, "audio.wav");
        sim_add_ticker(ticker, NULL);
        S.inited = true;
        sim_log(COMP, "TLV320AIC3100 at I2C 0x%02x, AVDD %.2f V, IOVDD %.2f V, RESET %s at start", AIC_I2C_ADDR,
                S.avdd, S.iovdd, S.in_reset ? "low" : "high");
}

static void note_ns(const char *key, uint64_t v)
{
        if (v == NONE)
                sim_note(COMP, key, "n/a");
        else
                sim_note(COMP, key, "%llu", (unsigned long long)v);
}

void codec_aic3100_finish(void)
{
        if (!S.inited)
                return;
        sim_lock();
        uint64_t now = sim_now_ns();
        struct tree t;
        char desc[512];

        flush_ring();
        compute_tree(&t);
        describe_tree(&t, desc, sizeof(desc));
        double wclk = measured_wclk_hz(), bclk = measured_bclk_hz();

        if (S.dac_ever_on && !S.in_reset)
                check_clock_tree("end of run", now);
        if (!S.tree_noted) {
                sim_note(COMP, "clock_tree", "%s", desc);
                sim_note(COMP, "dac_fs_computed_hz", "%.4f", t.fs);
        }
        sim_note(COMP, "mclk_measured_hz", "%.3f (duty %.2f)", S.mclk_hz, S.mclk_duty);
        sim_note(COMP, "wclk_measured_hz", "%.4f", wclk);
        sim_note(COMP, "bclk_measured_hz", "%.1f", bclk);
        if (S.wclk_per_n)
                sim_note(COMP, "wclk_period_ns_min_max", "%llu %llu", (unsigned long long)S.wclk_per_min,
                         (unsigned long long)S.wclk_per_max);
        if (S.bclk_per_n)
                sim_note(COMP, "bclk_period_ns_min_max", "%llu %llu", (unsigned long long)S.bclk_per_min,
                         (unsigned long long)S.bclk_per_max);
        sim_note(COMP, "interface", "%s, %d-bit words, BCLK %s, WCLK %s, data offset %d, BCLK %sinverted: DIN sampled on "
                 "BCLK %s edges, %s", S.fmt >= 0 ? fmt_name[S.fmt] : "?", S.wlen, S.bclk_out ? "output (master)" : "input",
                 S.wclk_out ? "output (master)" : "input", S.offset, (P0(29) & 8) ? "" : "not ",
                 S.sample_level ? "rising" : "falling",
                 S.fmt == FMT_I2S ? "left channel while WCLK low" : S.fmt == FMT_DSP ? "left then right after the WCLK pulse" :
                 "left channel while WCLK high");
        sim_note(COMP, "bits_per_half", "%d", S.nominal_bits);
        sim_note(COMP, "frames_received", "%llu", (unsigned long long)S.frames);
        sim_note(COMP, "frames_dac_on", "%llu", (unsigned long long)S.frames_gated);
        sim_note(COMP, "frames_bit_errors", "%llu", (unsigned long long)S.frames_bad);
        sim_note(COMP, "frames_while_dac_not_ready", "%llu", (unsigned long long)S.frames_while_dac_unready);
        note_ns("min_bclk_high_ns", S.min_bclk_high);
        note_ns("min_bclk_low_ns", S.min_bclk_low);
        note_ns("min_din_setup_ns", S.min_din_setup);
        note_ns("min_din_hold_ns", S.min_din_hold);
        note_ns("min_wclk_setup_ns", S.min_wclk_setup);
        note_ns("min_wclk_hold_ns", S.min_wclk_hold);

        /* slave-mode interface timing, 5.8 (IOVDD 3.3 V: 6 ns setup / hold; 1.1 V: 8 ns) */
        uint64_t su = S.iovdd < 2.0 ? 8 : 6;
        if (S.frames) {
                if (S.min_bclk_high < BCLK_HL_MIN_NS || S.min_bclk_low < BCLK_HL_MIN_NS)
                        violation("bclk-hl", "BCLK high %llu ns / low %llu ns, 5.8 requires >= 35 ns",
                                  (unsigned long long)S.min_bclk_high, (unsigned long long)S.min_bclk_low);
                if (S.min_din_setup < su || S.min_din_hold < su)
                        violation("din-setup-hold", "DIN setup %llu ns / hold %llu ns around the sampling BCLK edge, 5.8 "
                                  "requires >= %llu ns", (unsigned long long)S.min_din_setup,
                                  (unsigned long long)S.min_din_hold, (unsigned long long)su);
                if (S.min_wclk_setup < su || S.min_wclk_hold < su)
                        violation("wclk-setup-hold", "WCLK setup %llu ns / hold %llu ns around the sampling BCLK edge, 5.8 "
                                  "requires >= %llu ns", (unsigned long long)S.min_wclk_setup,
                                  (unsigned long long)S.min_wclk_hold, (unsigned long long)su);
        }
        if (S.frames_bad)
                violation("frame-bits", "%llu of %llu frames had a wrong number of BCLKs per WCLK half (nominal %d, word "
                          "length %d, offset %d; 7.3.13.1: BCLKs per frame >= 2 x word length, offset < BCLKs - word length)",
                          (unsigned long long)S.frames_bad, (unsigned long long)S.frames, S.nominal_bits, S.wlen, S.offset);
        if (S.nominal_bits && S.fmt != FMT_DSP && S.nominal_bits < S.wlen)
                violation("frame-short", "only %d BCLKs per WCLK half for %d-bit words", S.nominal_bits, S.wlen);

        /* WCLK vs DAC_fS: in slave mode the DAC runs at CODEC_CLKIN / (NDAC MDAC DOSR); WCLK must carry exactly that
         * rate, otherwise the codec has to drop or repeat samples. */
        if (S.frames_gated && wclk > 0 && t.fs > 0) {
                double ppm = (wclk - t.fs) / t.fs * 1e6;
                double slip_s = fabs(wclk - t.fs) > 0 ? 1.0 / fabs(wclk - t.fs) : INFINITY;
                sim_note(COMP, "fs_mismatch_ppm", "%.2f", ppm);
                sim_note(COMP, "fs_slip_every_s", "%.3f", slip_s);
                if (fabs(ppm) > FS_MISMATCH_FAIL_PPM)
                        violation("fs-mismatch", "WCLK %.3f Hz but DAC_fS from the clock tree is %.3f Hz (%.0f ppm): the "
                                  "DAC loses or repeats a sample every %.3f s", wclk, t.fs, ppm, slip_s);
                else if (fabs(ppm) > 1.0)
                        advisory("fs-mismatch-small", "WCLK %.4f Hz vs DAC_fS %.4f Hz from CODEC_CLKIN: %.2f ppm, one "
                                 "sample slip about every %.2f s (MCLK and the I2S PIO are not divided from a common "
                                 "audio clock)", wclk, t.fs, ppm, slip_s);
        }
        if (S.dac_ever_on && !S.frames_gated)
                advisory("no-audio", "DAC was powered but no complete frames arrived while it was on and unmuted");

        /* output state */
        double gl = dac_gain_db(0), gr = dac_gain_db(1);
        sim_note(COMP, "dac_power", "left %s, right %s (page 0 / register 63 = 0x%02x)", S.dacl_pwr ? "on" : "off",
                 S.dacr_pwr ? "on" : "off", P0(63));
        sim_note(COMP, "dac_mute", "page 0 / register 64 = 0x%02x: left %s, right %s", P0(64),
                 (P0(64) & 8) ? "muted" : "unmuted", (P0(64) & 4) ? "muted" : "unmuted");
        char el[16], er[16];
        snprintf(el, sizeof(el), gl < -100 ? "mute" : "%.1f dB", gl);
        snprintf(er, sizeof(er), gr < -100 ? "mute" : "%.1f dB", gr);
        sim_note(COMP, "dac_volume", "%s; registers 65/66: L %.1f dB R %.1f dB; effective digital gain L %s, R %s%s",
                 (P0(116) & 0x80) ? "pin-controlled (VOL/MICDET, page 0 / register 116 D7 = 1)" : "register-controlled",
                 reg_vol_db(P0(65)), reg_vol_db(P0(66)), el, er,
                 (P0(116) & 0x80) ? " (from the assumed VOL/MICDET voltage)" : "");
        if (S.frames_gated && (gl > -100 || gr > -100)) {
                double pk = 20 * log10((S.peak_l > S.peak_r ? S.peak_l : S.peak_r) / 32768.0 + 1e-12);
                double g = gl > gr ? gl : gr;
                sim_note(COMP, "peak_dbfs_in_out", "input peak %.1f dBFS, after digital gain %.1f dBFS%s", pk, pk + g,
                         pk + g > 0 ? " (clips)" : "");
        }
        sim_note(COMP, "headphone", "HPL %s, HPR %s (page 1 / register 31 = 0x%02x); HPL 0x%02x HPR 0x%02x (reg 40/41: "
                 "PGA %d / %d dB, %s / %s); analog volume reg 36 0x%02x reg 37 0x%02x; routing reg 35 0x%02x",
                 S.hpl_pwr ? "powered" : "off", S.hpr_pwr ? "powered" : "off", P1(31), P1(40), P1(41),
                 (P1(40) >> 3) & 15, (P1(41) >> 3) & 15, (P1(40) & 4) ? "unmuted" : "muted",
                 (P1(41) & 4) ? "unmuted" : "muted", P1(36), P1(37), P1(35));
        sim_note(COMP, "speaker", "class-D %s (page 1 / register 32 = 0x%02x, register 42 = 0x%02x %s, register 38 = 0x%02x)",
                 S.spk_pwr ? "powered" : "off", P1(32), P1(42), (P1(42) & 4) ? "unmuted" : "muted", P1(38));
        if (S.spk_peak_a_max > 0) {
                double lim = SPK_FS_PEAK_V_6DB / SPK_RL_MIN_OHM;
                sim_note(COMP, "speaker_peak_current", "%.2f A worst case into %.1f ohm (register 38 = 0x%02x, "
                         "register 42 = 0x%02x); limit %.2f A (full scale into the %.0f ohm minimum)",
                         S.spk_peak_a_max, SPK_LOAD_OHM_MIN, S.spk_peak_r38, S.spk_peak_r42, lim, SPK_RL_MIN_OHM);
                if (S.spk_peak_a_max > lim * 1.001)
                        violation("spk-load-current", "class-D worst-case peak %.2f A into the %.1f ohm speaker pair "
                                  "exceeds %.2f A (4 ohm minimum, SLAS667C 5.3): attenuate the speaker path",
                                  S.spk_peak_a_max, SPK_LOAD_OHM_MIN, lim);
        }
        if (S.spk_trips || S.spk_short_phys)
                sim_note(COMP, "speaker_overcurrent", "%d trip(s), %d power-stage reset(s), fault %s at the end, "
                         "stage %s", S.spk_trips, S.spk_stage_resets, S.spk_short_phys ? "present" : "gone",
                         !S.spk_pwr ? "powered down" : S.spk_tripped ? "latched off" : "running");
        sim_note(COMP, "timer_clock_hz", "%.0f (page 3 / register 16 = 0x%02x)", timer_clk_hz(), S.r[3][16]);

        uint32_t rate = (uint32_t)lround(wclk > 0 ? wclk : t.fs > 0 ? t.fs : 48000);
        if (S.wav_raw.f) { wav_header(S.wav_raw.f, rate, S.wav_raw.frames); fclose(S.wav_raw.f); S.wav_raw.f = NULL; }
        if (S.wav_dac.f) { wav_header(S.wav_dac.f, rate, S.wav_dac.frames); fclose(S.wav_dac.f); S.wav_dac.f = NULL; }
        sim_note(COMP, "wav_rate_hz", "%u", rate);
        sim_note(COMP, "wav_frames", "audio.wav %u, audio_raw.wav %u", S.wav_dac.frames, S.wav_raw.frames);
        if (S.reglog) { fclose(S.reglog); S.reglog = NULL; }
        S.inited = false;
        sim_unlock();
}
