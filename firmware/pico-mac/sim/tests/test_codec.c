/*
 * Unit test for the TLV320AIC3100 model (sim/models/codec_aic3100.c) with stand-in sim.h functions.
 *
 * Fake board: SDA 4, SCL 5, MCLK 14, BCLK 11, WCLK 10, codec DIN 9 (MCU -> codec), codec DOUT 8, RESET 16,
 * GPIO1 15; supply / analog pins as on the notebook mainboard netlist (U5).
 *
 * The test replays, step by step, what src/audio.c does at boot on the notebook board at clk_sys = 300 MHz:
 *   audio_hw_init()     RESET low, MCLK PWM (audio_mclk_init(15 MHz)), I2C0 on GPIO4/5
 *   audio_i2s_init()    PIO i2s_audio_out_wclk_first starts and stalls on an empty FIFO (WCLK high, BCLK low)
 *   audio_codec_release() RESET high, 2 ms
 *   codec_probe(), codec_init()  the exact I2C transactions, including the page-select caching of
 *                       codec_select_page() and codec_apply_sample_rate()'s PLL arithmetic
 *   DMA start           I2S frames exactly as the PIO program clocks them (left-justified 32-bit slots, MSB first,
 *                       WCLK high = left, 3 PIO cycles per bit + 1 per half), 16-bit PCM in the top half of the slot
 *   codec_capture_status() the four status reads audio_task() does
 * The stream carries a 1 kHz sine, left 16000 and right 8000 peak, so channel order is checked too (the firmware
 * itself sends the same mono sample in both slots). Then: one deliberately broken frame (31 BCLKs in a right half)
 * to prove the bit-count check, and the headset / INT1 path (first as the firmware leaves it, then with headset
 * detection enabled by the test).
 *
 * Pass = decoded audio.wav has the right frequency / amplitude / channel order, the codec_regs.log exists, and the
 * set of reported failures is exactly the expected one: the firmware findings listed in expected_fail[] (each is a
 * datasheet violation in the firmware's configuration, see the model) plus the test's own broken frame. Any other
 * failure - in particular any clock-tree limit - fails the test.
 */
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

#include "../hal/sim.h"
#include "../models/codec_aic3100.h"

/* ================================================================== fake simulator */
#define NG SIM_NUM_GPIO
#define G_SDA 4
#define G_SCL 5
#define G_DOUT 8        /* codec DOUT -> MCU */
#define G_DIN 9         /* MCU -> codec DIN */
#define G_WCLK 10
#define G_BCLK 11
#define G_MCLK 14
#define G_GPIO1 15
#define G_RESET 16

static uint64_t now_ns;
static char out_dir[512] = "out_codec";
static FILE *simlog;
static int mcu_oe[NG], mcu_out[NG], dev_drive[NG], pull[NG], level[NG];
static struct { sim_pin_cb cb; void *ctx; } watch[NG][4];
static int nwatch[NG];
static int contention;
static struct { sim_tick_fn fn; void *ctx; } tickers[8];
static int ntickers;
static uint64_t next_tick;
static sim_i2c_target_t target;
static bool have_target;
static double pwm_hz[NG];

static char fails[64][1200];
static int nfails;
static struct { char key[64]; char val[600]; } notes[128];
static int nnotes;

uint64_t sim_now_ns(void) { return now_ns; }
void sim_lock(void) {}
void sim_unlock(void) {}
const char *sim_out_dir(void) { return out_dir; }

void sim_log(const char *component, const char *fmt, ...)
{
        va_list ap;
        if (!simlog)
                return;
        fprintf(simlog, "%12.6f ms [%s] ", now_ns / 1e6, component);
        va_start(ap, fmt);
        vfprintf(simlog, fmt, ap);
        va_end(ap);
        fputc('\n', simlog);
}

void sim_fail(const char *component, const char *fmt, ...)
{
        va_list ap;
        char buf[1200];
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (nfails < 64)
                snprintf(fails[nfails++], sizeof(fails[0]), "%s", buf);
        printf("  SIM_FAIL %s @%.3f ms: %s\n", component, now_ns / 1e6, buf);
}

void sim_note(const char *component, const char *key, const char *fmt, ...)
{
        va_list ap;
        char buf[600];
        (void)component;
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (nnotes < 128) {
                snprintf(notes[nnotes].key, sizeof(notes[0].key), "%s", key);
                snprintf(notes[nnotes].val, sizeof(notes[0].val), "%s", buf);
                nnotes++;
        }
}

static const char *note(const char *key)
{
        for (int i = nnotes - 1; i >= 0; i--)
                if (!strcmp(notes[i].key, key))
                        return notes[i].val;
        return NULL;
}

static int resolve(int g)
{
        if (mcu_oe[g]) return mcu_out[g];
        if (dev_drive[g] >= 0) return dev_drive[g];
        if (pull[g] >= 0) return pull[g];
        return 0;
}

static void pin_update(int g)
{
        int l = resolve(g);
        if (l == level[g])
                return;
        level[g] = l;
        for (int i = 0; i < nwatch[g]; i++)
                watch[g][i].cb(watch[g][i].ctx, g, l, now_ns);
}

int sim_pin_level(int gpio) { return level[gpio]; }

void sim_pin_drive(int gpio, int lvl)
{
        if (lvl >= 0 && mcu_oe[gpio]) {
                contention++;
                printf("  CONTENTION on GPIO%d\n", gpio);
        }
        dev_drive[gpio] = lvl;
        pin_update(gpio);
}

void sim_pin_watch(int gpio, sim_pin_cb cb, void *ctx)
{
        watch[gpio][nwatch[gpio]].cb = cb;
        watch[gpio][nwatch[gpio]].ctx = ctx;
        nwatch[gpio]++;
}

static void mcu_drive(int g, int l) { mcu_oe[g] = 1; mcu_out[g] = l; pin_update(g); }
static void mcu_input(int g, int pl) { mcu_oe[g] = 0; pull[g] = pl; pin_update(g); }

static const struct { const char *fn; int g; const char *net; } wires[] = {
        { "SDA", G_SDA, "I2C0_SDA" }, { "SCL", G_SCL, "I2C0_SCL" },
        { "MCLK", G_MCLK, "/audio/I2S_MCLK_AIC" }, { "BCLK", G_BCLK, "/audio/I2S_BCLK_AIC" },
        { "WCLK", G_WCLK, "/audio/I2S_WCLK_AIC" }, { "DIN", G_DIN, "/audio/I2S_DIN_AIC" },
        { "DOUT", G_DOUT, "/audio/I2S_DOUT_AIC" }, { "RESET", G_RESET, "CODEC_RST_N" },
        { "GPIO1", G_GPIO1, "CODEC_INT" },
        { "AVDD", SIM_WIRE_HIGH, "+3V3" }, { "HPVDD", SIM_WIRE_HIGH, "+3V3" }, { "IOVDD", SIM_WIRE_HIGH, "+3V3" },
        { "DVDD", SIM_WIRE_HIGH, "/audio/+1V8_CODEC" }, { "SPKVDD", SIM_WIRE_HIGH, "/audio/SPKVDD" },
        { "AVSS", SIM_WIRE_LOW, "GND" }, { "DVSS", SIM_WIRE_LOW, "GND" }, { "IOVSS", SIM_WIRE_LOW, "GND" },
        { "HPVSS", SIM_WIRE_LOW, "GND" }, { "SPKVSS", SIM_WIRE_LOW, "GND" },
        { "VOL/MICDET", SIM_WIRE_OTHER, "/audio/HS_MIC" }, { "MICBIAS", SIM_WIRE_OTHER, "/audio/MICBIAS" },
        { "MIC1RP", SIM_WIRE_OTHER, "/audio/MIC1RP" }, { "HPL", SIM_WIRE_OTHER, "/audio/HPL_OUT" },
        { "HPR", SIM_WIRE_OTHER, "/audio/HPR_OUT" }, { "SPKP", SIM_WIRE_OTHER, "/audio/SPK_P" },
        { "SPKM", SIM_WIRE_OTHER, "/audio/SPK_N" },
};

int sim_wire(const char *device, const char *fn)
{
        if (strcmp(device, "codec"))
                return SIM_WIRE_NC;
        for (size_t i = 0; i < sizeof(wires) / sizeof(wires[0]); i++)
                if (!strcmp(wires[i].fn, fn))
                        return wires[i].g;
        return SIM_WIRE_NC;
}

const char *sim_wire_net(const char *device, const char *fn)
{
        if (strcmp(device, "codec"))
                return "";
        for (size_t i = 0; i < sizeof(wires) / sizeof(wires[0]); i++)
                if (!strcmp(wires[i].fn, fn))
                        return wires[i].net;
        return "";
}

void sim_add_ticker(sim_tick_fn fn, void *ctx) { tickers[ntickers].fn = fn; tickers[ntickers].ctx = ctx; ntickers++; }

double sim_pwm_freq_on_gpio(int gpio, double *duty)
{
        if (duty) *duty = pwm_hz[gpio] > 0 ? 0.5 : 0;
        return pwm_hz[gpio];
}

void sim_i2c_add_target(const sim_i2c_target_t *t) { target = *t; have_target = true; }

/* Advance simulated time, running the device tickers every 20 us. */
static void run_until(uint64_t t)
{
        while (next_tick <= t) {
                now_ns = next_tick;
                for (int i = 0; i < ntickers; i++)
                        tickers[i].fn(tickers[i].ctx, now_ns);
                next_tick += 20000;
        }
        if (t > now_ns)
                now_ns = t;
}

static void busy_wait_ms(uint32_t ms) { run_until(now_ns + (uint64_t)ms * 1000000u); }

/* ================================================================== Pico SDK I2C as the HAL delivers it */
#define PICO_ERROR_GENERIC (-1)
#define I2C_BIT_NS 10000u      /* 100 kHz (AUDIO_I2C_BAUD_HZ) */

static int i2c_write_timeout_us(uint8_t addr, const uint8_t *src, size_t len, bool nostop)
{
        run_until(now_ns + (len + 1) * 9 * I2C_BIT_NS + 2 * I2C_BIT_NS);
        /* The HAL delivers only to a target on the pins I2C0 is muxed to (GPIO4 / GPIO5). */
        if (!have_target || target.addr != addr || target.sda_gpio != G_SDA || target.scl_gpio != G_SCL)
                return PICO_ERROR_GENERIC;
        int n = target.write(target.ctx, src, len, !nostop);
        return n == (int)len ? (int)len : PICO_ERROR_GENERIC;
}

static int i2c_read_timeout_us(uint8_t addr, uint8_t *dst, size_t len, bool nostop)
{
        run_until(now_ns + (len + 1) * 9 * I2C_BIT_NS + 2 * I2C_BIT_NS);
        if (!have_target || target.addr != addr || target.sda_gpio != G_SDA || target.scl_gpio != G_SCL)
                return PICO_ERROR_GENERIC;
        int n = target.read(target.ctx, dst, len, !nostop);
        return n == (int)len ? (int)len : PICO_ERROR_GENERIC;
}

/* ================================================================== src/audio.c, replayed */
#define CLK_SYS_HZ                       300000000u
#define AUDIO_TARGET_MCLK_HZ             15000000u
#define AUDIO_I2S_CYCLES_PER_FRAME       194u
#define CODEC_PLL_P                      1u
#define CODEC_PLL_R                      1u
#define CODEC_NDAC_DIV                   8u
#define CODEC_MDAC_DIV                   4u
#define CODEC_DOSR_DIV                   128u
#define CODEC_PLL_CLK_MIN_HZ             80000000u
#define CODEC_PLL_CLK_MAX_HZ             110000000u
#define MAC_SOUND_FRAME_SAMPLES          370u
#define MAC_SOUND_VTICK_HZ               60u
#define AUDIO_SAMPLE_RATE_NUM            (MAC_SOUND_FRAME_SAMPLES * MAC_SOUND_VTICK_HZ)
#define AUDIO_SAMPLE_RATE_DEN            1u
#define AUDIO_SAMPLE_RATE_HZ             ((AUDIO_SAMPLE_RATE_NUM + (AUDIO_SAMPLE_RATE_DEN / 2u)) / AUDIO_SAMPLE_RATE_DEN)
#define AUDIO_CODEC_ADDR_MIN             0x18u
#define AUDIO_CODEC_ADDR_MAX             0x1bu
#define AIC_PAGECTL 0u
#define AIC_RESET 1u
#define AIC_CLKMUX 4u
#define AIC_PLLPR 5u
#define AIC_PLLJ 6u
#define AIC_PLLDMSB 7u
#define AIC_PLLDLSB 8u
#define AIC_NDAC 11u
#define AIC_MDAC 12u
#define AIC_DOSRMSB 13u
#define AIC_DOSRLSB 14u
#define AIC_IFACE1 27u
#define AIC_INT1CTRL 48u
#define AIC_GPIO1CTRL 51u
#define AIC_DACFLAG1 37u
#define AIC_HPDRIVER 31u
#define AIC_SPKAMP 32u
#define AIC_DACMIXERROUTE 35u
#define AIC_LANALOGHPL 36u
#define AIC_RANALOGHPR 37u
#define AIC_HPLGAIN 40u
#define AIC_HPRGAIN 41u
#define AIC_DACSETUP 63u
#define AIC_DACMUTE 64u
#define AIC_LDACVOL 65u
#define AIC_RDACVOL 66u
#define AIC_VOLMICDET 116u
#define AIC_PM_MASK 0x80u

static uint8_t codec_addr;
static uint8_t codec_page = 0xffu;
static const char *codec_error_step;
static uint32_t audio_mclk_actual_hz;

static bool codec_fail(const char *step, uint8_t page, uint8_t reg, int rc)
{
        codec_error_step = step;
        printf("  firmware codec_fail(%s, page %u, reg %u, rc %d)\n", step, page, reg, rc);
        return false;
}

static bool codec_select_page(uint8_t page)
{
        uint8_t buf[2];
        int rc;
        if (codec_page == page)
                return true;
        buf[0] = AIC_PAGECTL;
        buf[1] = page;
        rc = i2c_write_timeout_us(codec_addr, buf, sizeof(buf), false);
        if (rc != (int)sizeof(buf))
                return codec_fail("set-page", 0xffu, AIC_PAGECTL, rc);
        codec_page = page;
        return true;
}

static bool codec_write_reg(uint8_t page, uint8_t reg, uint8_t value)
{
        uint8_t buf[2];
        int rc;
        if (!codec_select_page(page))
                return false;
        buf[0] = reg;
        buf[1] = value;
        rc = i2c_write_timeout_us(codec_addr, buf, sizeof(buf), false);
        if (rc != (int)sizeof(buf))
                return codec_fail("write", page, reg, rc);
        return true;
}

static bool codec_read_reg(uint8_t page, uint8_t reg, uint8_t *value)
{
        int rc;
        if (!codec_select_page(page))
                return false;
        rc = i2c_write_timeout_us(codec_addr, &reg, 1, true);
        if (rc != 1)
                return codec_fail("read-addr", page, reg, rc);
        rc = i2c_read_timeout_us(codec_addr, value, 1, false);
        if (rc != 1)
                return codec_fail("read-data", page, reg, rc);
        return true;
}

static bool codec_probe(void)
{
        uint8_t value = 0;
        for (uint8_t addr = AUDIO_CODEC_ADDR_MIN; addr <= AUDIO_CODEC_ADDR_MAX; addr++) {
                codec_addr = addr;
                codec_page = 0xffu;
                if (codec_read_reg(0, AIC_PAGECTL, &value))
                        return true;
        }
        return false;
}

static bool codec_apply_sample_rate(uint32_t sample_rate_hz)
{
        uint32_t pll_clk_hz;
        uint64_t pll_k_x10000;
        uint8_t pll_j;
        uint16_t pll_d;

        if (!audio_mclk_actual_hz)
                return codec_fail("mclk", 0xffu, 0xffu, 0);
        pll_clk_hz = sample_rate_hz * CODEC_NDAC_DIV * CODEC_MDAC_DIV * CODEC_DOSR_DIV;
        if (pll_clk_hz < CODEC_PLL_CLK_MIN_HZ || pll_clk_hz > CODEC_PLL_CLK_MAX_HZ)
                return codec_fail("pll-clk-range", 0, AIC_PLLJ, (int)pll_clk_hz);
        pll_k_x10000 = (((uint64_t)pll_clk_hz) * 10000u + (audio_mclk_actual_hz / 2u)) / audio_mclk_actual_hz;
        pll_j = (uint8_t)(pll_k_x10000 / 10000u);
        pll_d = (uint16_t)(pll_k_x10000 % 10000u);
        printf("  firmware PLL: target PLL_CLK %u Hz, MCLK %u Hz -> J %u D %u\n", pll_clk_hz, audio_mclk_actual_hz,
               pll_j, pll_d);
        if (pll_j == 0 || pll_j > 63u)
                return codec_fail("pll-range", 0, AIC_PLLJ, pll_j);
        if (!codec_write_reg(0, AIC_PLLPR, ((CODEC_PLL_P & 0x7u) << 4) | (CODEC_PLL_R & 0x0fu)) ||
            !codec_write_reg(0, AIC_NDAC, CODEC_NDAC_DIV & 0x7fu) ||
            !codec_write_reg(0, AIC_MDAC, CODEC_MDAC_DIV & 0x7fu) ||
            !codec_write_reg(0, AIC_CLKMUX, 0x03u) ||
            !codec_write_reg(0, AIC_PLLJ, pll_j) ||
            !codec_write_reg(0, AIC_PLLDMSB, (uint8_t)(pll_d >> 8)) ||
            !codec_write_reg(0, AIC_PLLDLSB, (uint8_t)pll_d) ||
            !codec_write_reg(0, AIC_DOSRMSB, (uint8_t)(CODEC_DOSR_DIV >> 8)) ||
            !codec_write_reg(0, AIC_DOSRLSB, (uint8_t)CODEC_DOSR_DIV) ||
            !codec_write_reg(0, AIC_NDAC, AIC_PM_MASK | CODEC_NDAC_DIV) ||
            !codec_write_reg(0, AIC_MDAC, AIC_PM_MASK | CODEC_MDAC_DIV) ||
            !codec_write_reg(0, AIC_PLLPR, AIC_PM_MASK | ((CODEC_PLL_P & 0x7u) << 4) | (CODEC_PLL_R & 0x0fu)))
                return false;
        busy_wait_ms(10);
        return true;
}

static bool codec_init(void)
{
        codec_error_step = "none";
        codec_page = 0xffu;
        if (!codec_write_reg(0, AIC_RESET, 0x01u))
                return false;
        busy_wait_ms(2);
        codec_page = 0xffu;
        if (!codec_write_reg(0, AIC_IFACE1, 0xf0u) ||
            !codec_apply_sample_rate(AUDIO_SAMPLE_RATE_HZ) ||
            !codec_write_reg(0, AIC_INT1CTRL, 0x09u) ||
            !codec_write_reg(0, AIC_GPIO1CTRL, 0x14u))
                return false;
        if (!codec_write_reg(1, AIC_HPDRIVER, 0x14u)) return false;
        if (!codec_write_reg(1, AIC_DACMIXERROUTE, 0x44u)) return false;
        if (!codec_write_reg(1, AIC_LANALOGHPL, 0x80u)) return false;
        if (!codec_write_reg(1, AIC_RANALOGHPR, 0x80u)) return false;
        if (!codec_write_reg(1, AIC_HPLGAIN, 0x36u)) return false;
        if (!codec_write_reg(1, AIC_HPRGAIN, 0x36u)) return false;
        if (!codec_write_reg(0, AIC_DACSETUP, 0xd4u) ||
            !codec_write_reg(0, AIC_DACMUTE, 0x00u) ||
            !codec_write_reg(0, AIC_LDACVOL, 0x00u) ||
            !codec_write_reg(0, AIC_RDACVOL, 0x00u) ||
            !codec_write_reg(0, AIC_VOLMICDET, 0x92u))
                return false;
        if (!codec_write_reg(1, AIC_HPDRIVER, 0xd4u))
                return false;
        return true;
}

/* audio_mclk_init(): PWM wrap / divider search, as in src/audio.c */
static uint32_t audio_mclk_init(uint32_t target_hz)
{
        const uint32_t sys_hz = CLK_SYS_HZ;
        uint32_t best_wrap = 0, best_div16 = 0, best_actual = 0;
        uint64_t best_error = UINT64_MAX;
        for (uint32_t wrap = 1; wrap <= 255u; wrap++) {
                uint64_t denom = (uint64_t)target_hz * (wrap + 1u);
                uint32_t div16 = (uint32_t)((((uint64_t)sys_hz << 4) + (denom / 2u)) / denom);
                if (div16 < 16u || div16 > 4095u)
                        continue;
                uint32_t actual = (uint32_t)((((uint64_t)sys_hz << 4) / div16) / (wrap + 1u));
                uint64_t error = actual > target_hz ? actual - target_hz : target_hz - actual;
                if (error < best_error) {
                        best_error = error;
                        best_wrap = wrap;
                        best_div16 = div16;
                        best_actual = actual;
                        if (!error)
                                break;
                }
        }
        printf("  firmware MCLK: PWM wrap %u, div %u + %u/16 -> %u Hz (duty %u/%u)\n", best_wrap, best_div16 >> 4,
               best_div16 & 15, best_actual, (best_wrap + 1u) / 2u, best_wrap + 1u);
        /* exact PWM output frequency */
        pwm_hz[G_MCLK] = (double)sys_hz * 16.0 / best_div16 / (best_wrap + 1u);
        return best_actual;
}

static uint32_t audio_i2s_divider_fixed8(void)
{
        uint64_t denom = (uint64_t)AUDIO_SAMPLE_RATE_NUM * AUDIO_I2S_CYCLES_PER_FRAME;
        uint64_t numer = (uint64_t)CLK_SYS_HZ * AUDIO_SAMPLE_RATE_DEN * 256u;
        uint32_t fixed8 = (uint32_t)((numer + (denom / 2u)) / denom);
        return fixed8 < 256u ? 256u : fixed8;
}

/* ================================================================== PIO i2s_audio_out_wclk_first, cycle by cycle */
static uint64_t pio_t0, pio_cyc;
static uint32_t pio_fixed8;

static void pio_cycle(int wclk, int bclk, int din)
{
        /* one SM cycle = fixed8/256 clk_sys cycles = fixed8 * 10 / 768 ns at 300 MHz */
        uint64_t t = pio_t0 + (pio_cyc * pio_fixed8 * 10u) / 768u;
        pio_cyc++;
        run_until(t);
        if (din >= 0)
                mcu_drive(G_DIN, din);
        mcu_drive(G_WCLK, wclk);
        mcu_drive(G_BCLK, bclk);
}

/* side-set bit 0 = WCLK (GPIO10), bit 1 = BCLK (GPIO11). */
static void pio_half(uint32_t word, int wclk, int nbits, bool do_set)
{
        if (do_set)
                pio_cycle(wclk, 0, -1);                                 /* set x, 31      side w,0 */
        for (int i = 0; i < nbits; i++) {
                pio_cycle(wclk, 0, (int)((word >> (31 - i)) & 1u));     /* out pins, 1    side w,0 */
                pio_cycle(wclk, 1, -1);                                 /* nop            side w,1 */
                pio_cycle(wclk, 0, -1);                                 /* jmp x--        side w,0 */
        }
}

static uint32_t audio_sample_to_slot(int16_t sample) { return ((uint32_t)(int32_t)sample) << 16; }

/* ================================================================== WAV analysis */
struct wavinfo { uint32_t rate, frames; int16_t *pcm; };

static bool wav_load(const char *name, struct wavinfo *w)
{
        char path[1024];
        uint8_t h[44];
        snprintf(path, sizeof(path), "%s/%s", out_dir, name);
        FILE *f = fopen(path, "rb");
        if (!f || fread(h, 1, 44, f) != 44 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVEfmt ", 8)) {
                if (f) fclose(f);
                return false;
        }
        uint16_t ch, bits;
        uint32_t data;
        memcpy(&ch, h + 22, 2);
        memcpy(&w->rate, h + 24, 4);
        memcpy(&bits, h + 34, 2);
        memcpy(&data, h + 40, 4);
        if (ch != 2 || bits != 16) {
                fclose(f);
                return false;
        }
        w->frames = data / 4;
        w->pcm = malloc((size_t)data + 4);
        size_t got = fread(w->pcm, 4, w->frames, f);
        fclose(f);
        w->frames = (uint32_t)got;
        return true;
}

struct chstat { double freq, peak, rms; };

static struct chstat analyse(const struct wavinfo *w, int ch, uint32_t from, uint32_t to)
{
        struct chstat s = { 0, 0, 0 };
        double first = -1, last = -1, sq = 0;
        int ncross = 0;
        for (uint32_t i = from; i < to; i++) {
                double x = w->pcm[2 * i + ch];
                sq += x * x;
                if (fabs(x) > s.peak) s.peak = fabs(x);
                if (i > from) {
                        double p = w->pcm[2 * (i - 1) + ch];
                        if (p < 0 && x >= 0) {
                                double t = (i - 1) + (-p) / (x - p);
                                if (first < 0) first = t;
                                last = t;
                                ncross++;
                        }
                }
        }
        s.rms = sqrt(sq / (to - from));
        if (ncross > 1)
                s.freq = (ncross - 1) / ((last - first) / w->rate);
        return s;
}

/* ================================================================== the test */
static const char *const expected_fail[] = {
        "[seq-pll-first]",              /* NDAC/MDAC powered before the PLL while CODEC_CLKIN = PLL_CLK */
        "[vol-pin-control]",            /* page 0 / register 116 = 0x92: DAC volume from the VOL/MICDET pin */
        "[timer-clock-divider]",        /* page 3 / register 16 left at MCLK/1 = 15 MHz instead of ~1 MHz */
        "[frame-bits]",                 /* the test's own broken frame */
};

static int nerr;
#define CHECK(cond, ...) do { if (!(cond)) { nerr++; printf("  CHECK FAILED: "); printf(__VA_ARGS__); printf("\n"); } \
                              else { printf("  ok: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int gpio1_rises;
static void watch_gpio1(void *ctx, int gpio, int lvl, uint64_t t) { (void)ctx; (void)gpio; (void)t; if (lvl) gpio1_rises++; }

int main(int argc, char **argv)
{
        if (argc > 1)
                snprintf(out_dir, sizeof(out_dir), "%s", argv[1]);
#ifdef _WIN32
        _mkdir(out_dir);
#else
        mkdir(out_dir, 0777);
#endif
        char path[1024];
        snprintf(path, sizeof(path), "%s/sim.log", out_dir);
        simlog = fopen(path, "w");

        for (int g = 0; g < NG; g++) {
                pull[g] = 0;            /* RP2350 pads reset with pull-down enabled */
                dev_drive[g] = -1;
                level[g] = 0;
        }
        sim_pin_watch(G_GPIO1, watch_gpio1, NULL);

        printf("== power-up, model init\n");
        codec_aic3100_init();

        printf("== audio_hw_init (RESET low, MCLK, I2C0)\n");
        run_until(1000000);
        mcu_drive(G_RESET, 0);
        audio_mclk_actual_hz = audio_mclk_init(AUDIO_TARGET_MCLK_HZ);
        mcu_input(G_GPIO1, 0);          /* GPIO_I2S_GPIO input, pull-down */
        mcu_input(G_DOUT, -1);          /* GPIO_I2S_DIN (codec DOUT) input, no pulls */
        pull[G_SDA] = pull[G_SCL] = 1;

        printf("== audio_i2s_init: PIO runs 'set x,31 side 01' then stalls on the empty FIFO\n");
        run_until(1200000);
        pio_fixed8 = audio_i2s_divider_fixed8();
        printf("  PIO clkdiv %u + %u/256 -> frame rate %.4f Hz, BCLK %.1f Hz average\n", pio_fixed8 >> 8,
               pio_fixed8 & 255, CLK_SYS_HZ * 256.0 / pio_fixed8 / AUDIO_I2S_CYCLES_PER_FRAME,
               CLK_SYS_HZ * 256.0 / pio_fixed8 / AUDIO_I2S_CYCLES_PER_FRAME * 64);
        mcu_drive(G_DIN, 0);
        mcu_drive(G_WCLK, 1);
        mcu_drive(G_BCLK, 0);

        printf("== audio_codec_release (RESET high, 2 ms)\n");
        run_until(1500000);
        mcu_drive(G_RESET, 1);
        busy_wait_ms(2);

        printf("== codec_probe / codec_init (the I2C sequence of src/audio.c)\n");
        bool probe = codec_probe();
        CHECK(probe && codec_addr == 0x18, "codec_probe finds the codec at 0x%02x", codec_addr);
        bool init = codec_init();
        CHECK(init, "codec_init() returns true (step %s)", codec_error_step);
        printf("  init done at %.3f ms\n", now_ns / 1e6);

        printf("== DMA start: 1.0 s of I2S, 1 kHz sine, left 16000 / right 8000\n");
        const uint32_t nframes = 22200;
        pio_t0 = now_ns + 1000;
        pio_cyc = 0;
        for (uint32_t n = 0; n < nframes; n++) {
                double ph = 2.0 * M_PI * 1000.0 * n / (double)AUDIO_SAMPLE_RATE_HZ;
                int16_t l = (int16_t)lrint(16000.0 * sin(ph));
                int16_t r = (int16_t)lrint(8000.0 * sin(ph));
                pio_half(audio_sample_to_slot(l), 1, 32, n != 0);       /* first 'set' ran before the stall */
                pio_half(audio_sample_to_slot(r), 0, 32, true);
        }
        pio_cycle(1, 0, -1);    /* wrap: set x,31 side 01, then stall on the empty FIFO */
        printf("  stream ended at %.3f ms\n", now_ns / 1e6);

        printf("== codec_capture_status (audio_task)\n");
        uint8_t dacflag = 0, irq44 = 0, hpdrv = 0, spk = 0;
        codec_read_reg(0, AIC_DACFLAG1, &dacflag);
        codec_read_reg(0, 44u, &irq44);
        codec_read_reg(1, AIC_HPDRIVER, &hpdrv);
        codec_read_reg(1, AIC_SPKAMP, &spk);
        printf("  DACFLAG1=0x%02x IRQ44=0x%02x HPDRV=0x%02x SPKAMP=0x%02x\n", dacflag, irq44, hpdrv, spk);
        CHECK((dacflag & 0xaa) == 0xaa, "page 0 / register 37 shows both DACs and HPL/HPR powered (0x%02x)", dacflag);
        CHECK(hpdrv == 0xd4, "page 1 / register 31 reads back 0xd4 (0x%02x)", hpdrv);

        printf("== broken frame: 31 BCLKs in one right half (bit-count check)\n");
        pio_t0 = now_ns + 1000;
        pio_cyc = 0;
        pio_half(audio_sample_to_slot(0), 1, 32, false);
        pio_half(audio_sample_to_slot(0), 0, 31, true);
        pio_half(audio_sample_to_slot(0), 1, 32, true);
        pio_half(audio_sample_to_slot(0), 0, 32, true);
        pio_cycle(1, 0, -1);

        printf("== headset plug with the firmware's settings (detection disabled)\n");
        int rises0 = gpio1_rises;
        codec_aic3100_inject_headset(1);
        busy_wait_ms(50);
        CHECK(gpio1_rises == rises0, "no INT1 on GPIO1 (%d edges): firmware leaves headset detection off",
              gpio1_rises - rises0);
        CHECK(note("headset-detect-off") != NULL, "model reports headset detection disabled");

        printf("== headset plug with detection enabled by the test (P0 R67 = 0x80, R48 = 0x89)\n");
        codec_write_reg(0, 67, 0x80);
        codec_write_reg(0, 48, 0x89);
        busy_wait_ms(5);
        codec_aic3100_inject_headset(0);
        busy_wait_ms(5);
        uint8_t v44 = 0;
        codec_read_reg(0, 44, &v44);    /* clear the removal event (plug was in when detection was enabled) */
        rises0 = gpio1_rises;
        codec_aic3100_inject_headset(2);
        busy_wait_ms(20);
        int pulses = gpio1_rises - rises0;
        uint8_t r67 = 0;
        codec_read_reg(0, 44, &v44);
        codec_read_reg(0, 67, &r67);
        int after = gpio1_rises;
        busy_wait_ms(5);
        CHECK(pulses > 0, "INT1 pulses on GPIO1 after insertion: %d", pulses);
        CHECK((v44 & 0x10) && (r67 & 0x60) == 0x60, "flags: reg44 0x%02x, reg67 0x%02x (headset with mic)", v44, r67);
        CHECK(gpio1_rises == after, "INT1 pulse train stops after reading register 44");
        CHECK(level[G_GPIO1] == 0, "GPIO1 driven low between interrupts");
        CHECK(contention == 0, "no pin contention");

        printf("== finish\n");
        codec_aic3100_finish();

        printf("== notes\n");
        for (int i = 0; i < nnotes; i++)
                printf("  %-28s %s\n", notes[i].key, notes[i].val);

        printf("== decoded audio\n");
        struct wavinfo dac = { 0 }, raw = { 0 };
        bool ok1 = wav_load("audio.wav", &dac), ok2 = wav_load("audio_raw.wav", &raw);
        CHECK(ok1 && ok2, "audio.wav and audio_raw.wav readable");
        if (ok1 && ok2) {
                printf("  audio.wav: %u frames at %u Hz; audio_raw.wav: %u frames\n", dac.frames, dac.rate, raw.frames);
                CHECK(dac.rate == 22200, "WAV rate = measured WCLK rounded = %u Hz", dac.rate);
                CHECK(raw.frames >= nframes - 2 && raw.frames <= nframes + 4, "raw frames %u ~ %u sent", raw.frames,
                      nframes);
                CHECK(dac.frames == raw.frames, "all frames arrived while the DAC was on and unmuted (%u / %u)",
                      dac.frames, raw.frames);
                uint32_t from = 100, to = nframes - 100;
                struct chstat L = analyse(&dac, 0, from, to), R = analyse(&dac, 1, from, to);
                printf("  left : %.4f Hz peak %.0f rms %.1f\n", L.freq, L.peak, L.rms);
                printf("  right: %.4f Hz peak %.0f rms %.1f\n", R.freq, R.peak, R.rms);
                CHECK(fabs(L.freq - 1000.0) < 0.5 && fabs(R.freq - 1000.0) < 0.5, "1 kHz on both channels");
                CHECK(L.peak >= 15900 && L.peak <= 16000, "left peak %.0f ~ 16000 (WCLK high slot = left)", L.peak);
                CHECK(R.peak >= 7950 && R.peak <= 8000, "right peak %.0f ~ 8000", R.peak);
                CHECK(fabs(L.rms - 16000 / M_SQRT2) < 160 && fabs(R.rms - 8000 / M_SQRT2) < 80, "rms matches a sine");
                bool same = true;
                for (uint32_t i = 0; i < dac.frames && i < raw.frames; i++)
                        if (dac.pcm[2 * i] != raw.pcm[2 * i] || dac.pcm[2 * i + 1] != raw.pcm[2 * i + 1])
                                same = false;
                CHECK(same, "audio.wav == audio_raw.wav sample for sample (routing L->L, R->R)");
        }
        const char *bad = note("frames_bit_errors");
        CHECK(bad && !strcmp(bad, "1"), "exactly one frame with a bit-count error (%s)", bad ? bad : "?");

        snprintf(path, sizeof(path), "%s/codec_regs.log", out_dir);
        FILE *rl = fopen(path, "r");
        int wlines = 0;
        if (rl) {
                char line[512];
                while (fgets(line, sizeof(line), rl))
                        if (strstr(line, " W  P"))
                                wlines++;
                fclose(rl);
        }
        CHECK(wlines >= 35, "codec_regs.log has %d register writes", wlines);

        printf("== failures reported by the model (%d)\n", nfails);
        bool seen[sizeof(expected_fail) / sizeof(expected_fail[0])] = { 0 };
        for (int i = 0; i < nfails; i++) {
                bool exp = false;
                for (size_t k = 0; k < sizeof(expected_fail) / sizeof(expected_fail[0]); k++)
                        if (!strncmp(fails[i], expected_fail[k], strlen(expected_fail[k]))) {
                                seen[k] = true;
                                exp = true;
                        }
                printf("  %s %s\n", exp ? "[expected]  " : "[UNEXPECTED]", fails[i]);
                if (!exp)
                        nerr++;
        }
        for (size_t k = 0; k < sizeof(expected_fail) / sizeof(expected_fail[0]); k++)
                CHECK(seen[k], "expected finding %s reported", expected_fail[k]);

        printf("\n%s: %d check(s) failed\n", nerr ? "TEST FAILED" : "TEST PASSED", nerr);
        if (simlog)
                fclose(simlog);
        return nerr ? 1 : 0;
}
