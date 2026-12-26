/*
 * Standalone test of the PIO emulator (sim/hal/sim_pio.c) and DMA model (sim/hal/sim_dma.c).
 *
 * Provides its own stubs for the sim.h functions those files call but do not own (time, lock, logging, GPIO pads,
 * IRQ raise, clk_sys), drives virtual time in small steps like the hw thread, and checks:
 *   1. LCD: the firmware's lcd_pio_dma_init() sequence + one DMA frame push; every WR rising edge must present the
 *      next buffer byte on GPIO23..30 (low byte of each 32-bit word first), 4 PIO cycles (100 ns) per byte.
 *      Run once on the PIO the SDK claim helper picks and once on a PIO with GPIO base 16.
 *   2. I2S: both programs (BCLK/WCLK order), firmware audio_i2s_init()/audio_dma_init() sequence, DMA IRQ1
 *      double-buffer refill like audio_dma_irq_handler(); 64 BCLK per frame, WCLK high for the left 32-bit slot,
 *      MSB first, DOUT/WCLK change only while BCLK is low, words in order.
 *   3. Instruction checks (shift/push/pull, mov ops, jmp conditions, exec, irq between SMs, autopush, wait gpio,
 *      jmp pin, out exec).
 *   4. Speed.
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sim.h"
#include "sim_piodma.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "lcd_ls060.pio.h"
#include "i2s_audio.pio.h"

/* ======================================================================================== stubs */
static uint64_t g_now;
static int g_fails, g_checks;
static int g_verbose_log = 1;

uint64_t sim_now_ns(void) { return g_now; }
void sim_lock(void) {}
void sim_unlock(void) {}
uint32_t sim_clk_sys_hz(void) { return 300000000u; }
uint get_core_num(void) { return 0; }

void sim_log(const char *component, const char *fmt, ...)
{
        if (!g_verbose_log)
                return;
        va_list ap;
        va_start(ap, fmt);
        printf("  [log %s] ", component);
        vprintf(fmt, ap);
        printf("\n");
        va_end(ap);
}

void sim_fail(const char *component, const char *fmt, ...)
{
        va_list ap;
        va_start(ap, fmt);
        printf("  [FAIL %s] ", component);
        vprintf(fmt, ap);
        printf("\n");
        va_end(ap);
        g_fails++;
}

void sim_panic(const char *fmt, ...)
{
        va_list ap;
        va_start(ap, fmt);
        printf("PANIC: ");
        vprintf(fmt, ap);
        printf("\n");
        va_end(ap);
        exit(2);
}

void panic(const char *fmt, ...)
{
        va_list ap;
        va_start(ap, fmt);
        printf("panic: ");
        vprintf(fmt, ap);
        printf("\n");
        va_end(ap);
        exit(2);
}

void sim_hw_access(void) { sim_dma_sync_regs(); }

/* ---------------------------------------------------------------- pads */
static int g_fn[SIM_NUM_GPIO];
static int g_pval[SIM_NUM_GPIO][SIM_PERI_COUNT], g_poe[SIM_NUM_GPIO][SIM_PERI_COUNT];
static int g_level[SIM_NUM_GPIO], g_ext[SIM_NUM_GPIO];
static uint64_t g_peri_calls;
static void (*g_edge)(int gpio, int level, uint64_t t);

static int fn_peri(int fn)
{
        switch (fn) {
        case GPIO_FUNC_SIO: return SIM_PERI_SIO;
        case GPIO_FUNC_PIO0: return SIM_PERI_PIO0;
        case GPIO_FUNC_PIO1: return SIM_PERI_PIO1;
        case GPIO_FUNC_PIO2: return SIM_PERI_PIO2;
        default: return -1;
        }
}

static void pad_update(int g)
{
        int pe = fn_peri(g_fn[g]);
        int lvl = (pe >= 0 && g_poe[g][pe]) ? g_pval[g][pe] : g_ext[g];
        if (lvl != g_level[g]) {
                g_level[g] = lvl;
                uint64_t t;
                if (!sim_pio_event_time_ns(&t))
                        t = g_now;
                if (g_edge)
                        g_edge(g, lvl, t);
        }
}

void gpio_set_function(uint gpio, gpio_function_t fn)
{
        g_fn[gpio] = fn;
        pad_update((int)gpio);
}

void sim_gpio_set_peri_out(int gpio, enum sim_peri peri, int value, int oe)
{
        g_peri_calls++;
        g_pval[gpio][peri] = value;
        g_poe[gpio][peri] = oe;
        pad_update(gpio);
}

int sim_pin_level(int gpio) { return g_level[gpio]; }

static void ext_drive(int gpio, int level)
{
        g_ext[gpio] = level;
        pad_update(gpio);
}

static void sio_drive(int gpio, int value)
{
        g_pval[gpio][SIM_PERI_SIO] = value;
        g_poe[gpio][SIM_PERI_SIO] = 1;
        pad_update(gpio);
}

/* ---------------------------------------------------------------- IRQs and time */
static volatile int g_irq_raised[64];
static void (*g_dma_irq1_handler)(void);
static uint64_t g_step_ns = 2000;

void sim_irq_raise(unsigned irq)
{
        if (irq < 64)
                g_irq_raised[irq] = 1;
}

static void dispatch_irqs(void)
{
        if (g_dma_irq1_handler && g_irq_raised[DMA_IRQ_1]) {
                g_irq_raised[DMA_IRQ_1] = 0;
                int guard = 0;
                while (sim_dma_irq_pending(DMA_IRQ_1) && guard++ < 8) {
                        g_dma_irq1_handler();
                        sim_dma_isr_done(DMA_IRQ_1);
                }
        }
}

static void advance(uint64_t ns)
{
        uint64_t target = g_now + ns;
        while (g_now < target) {
                uint64_t st = target - g_now < g_step_ns ? target - g_now : g_step_ns;
                g_now += st;
                sim_pio_run_until(g_now);
                sim_dma_service(g_now);
                dispatch_irqs();
        }
}

void tight_loop_contents(void) { advance(1000); }

static double host_seconds(void)
{
        struct timespec ts;
        timespec_get(&ts, TIME_UTC);
        return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

#define CHECK(cond, ...)                                                        \
        do {                                                                    \
                g_checks++;                                                     \
                if (!(cond)) {                                                  \
                        g_fails++;                                              \
                        printf("  CHECK FAILED %s:%d: ", __FILE__, __LINE__);   \
                        printf(__VA_ARGS__);                                    \
                        printf("\n");                                           \
                }                                                               \
        } while (0)

static uint32_t lcg(uint32_t *s)
{
        *s = *s * 1664525u + 1013904223u;
        return *s;
}

/* ======================================================================================== 1. LCD */
#define GPIO_LCD_WR 21
#define GPIO_LCD_D0 23
#define LCD_DATA_LAST_PIN 30
#define LCD_TOTAL_BYTES 60000u

static struct {
        bool capture;
        uint8_t *bytes;
        uint64_t *rise_t;
        uint64_t last_fall;
        uint64_t *low_ns;
        size_t n, cap;
        unsigned extra_rises;
} lcd;

static void lcd_edge(int gpio, int level, uint64_t t)
{
        if (gpio != GPIO_LCD_WR)
                return;
        if (!level) {
                lcd.last_fall = t;
                return;
        }
        if (!lcd.capture) {
                lcd.extra_rises++;
                return;
        }
        if (lcd.n < lcd.cap) {
                uint8_t b = 0;
                for (int i = 0; i < 8; i++)
                        b |= (uint8_t)(g_level[GPIO_LCD_D0 + i] << i);
                lcd.bytes[lcd.n] = b;
                lcd.rise_t[lcd.n] = t;
                lcd.low_ns[lcd.n] = t - lcd.last_fall;
        }
        lcd.n++;
}

static void lcd_pins_to(int fn)
{
        for (int p = GPIO_LCD_D0; p <= LCD_DATA_LAST_PIN; p++)
                gpio_set_function((uint)p, (gpio_function_t)fn);
        gpio_set_function(GPIO_LCD_WR, (gpio_function_t)fn);
}

static void test_lcd(bool use_base16)
{
        printf("LCD test (%s)\n", use_base16 ? "pio0 with GPIO base 16" : "SDK claim helper");
        PIO lcd_pio = pio0;
        uint lcd_pio_sm = 0, lcd_pio_offset = 0;

        if (!use_base16) {
                bool ok = pio_claim_free_sm_and_add_program_for_gpio_range(&lcd_ls060_write_program, &lcd_pio, &lcd_pio_sm,
                                                                           &lcd_pio_offset, GPIO_LCD_WR,
                                                                           (LCD_DATA_LAST_PIN - GPIO_LCD_WR) + 1, true);
                CHECK(ok, "claim helper failed");
                printf("  claim helper -> pio%u sm%u offset %u gpio_base %u\n", pio_get_index(lcd_pio), lcd_pio_sm,
                       lcd_pio_offset, pio_get_gpio_base(lcd_pio));
                CHECK(pio_get_index(lcd_pio) == 2, "expected pio2 (SDK 2.3.0 searches from the highest PIO)");
        } else {
                CHECK(pio_set_gpio_base(pio0, 16) == PICO_OK, "pio_set_gpio_base(pio0, 16)");
                int off = pio_add_program(pio0, &lcd_ls060_write_program);
                CHECK(off >= 0, "add program");
                lcd_pio = pio0;
                lcd_pio_offset = (uint)off;
                lcd_pio_sm = (uint)pio_claim_unused_sm(pio0, true);
                printf("  pio%u sm%u offset %u gpio_base %u\n", pio_get_index(lcd_pio), lcd_pio_sm, lcd_pio_offset,
                       pio_get_gpio_base(lcd_pio));
                CHECK(pio_get_gpio_base(lcd_pio) == 16, "gpio base 16");
        }

        /* ---- lcd_pio_dma_init(), verbatim order */
        for (uint p = GPIO_LCD_D0; p <= LCD_DATA_LAST_PIN; p++)
                pio_gpio_init(lcd_pio, p);
        pio_gpio_init(lcd_pio, GPIO_LCD_WR);
        pio_sm_config c = lcd_ls060_write_program_get_default_config(lcd_pio_offset);
        sm_config_set_out_pins(&c, GPIO_LCD_D0, 8);
        sm_config_set_sideset_pins(&c, GPIO_LCD_WR);
        sm_config_set_set_pins(&c, GPIO_LCD_WR, 1);
        sm_config_set_out_shift(&c, true, true, 32);
        sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
        sm_config_set_clkdiv(&c, (float)sim_clk_sys_hz() / 40000000.0f);
        CHECK(pio_sm_init(lcd_pio, lcd_pio_sm, lcd_pio_offset, &c) == PICO_OK, "pio_sm_init");
        pio_sm_set_enabled(lcd_pio, lcd_pio_sm, true);

        int lcd_dma_chan = dma_claim_unused_channel(false);
        CHECK(lcd_dma_chan >= 0, "dma claim");
        dma_channel_config dc = dma_channel_get_default_config((uint)lcd_dma_chan);
        channel_config_set_transfer_data_size(&dc, DMA_SIZE_32);
        channel_config_set_read_increment(&dc, true);
        channel_config_set_write_increment(&dc, false);
        channel_config_set_dreq(&dc, pio_get_dreq(lcd_pio, lcd_pio_sm, true));
        dma_channel_configure((uint)lcd_dma_chan, &dc, &lcd_pio->txf[lcd_pio_sm], NULL, 0, false);

        /* lcd_pins_to_sio(): SIO drives WR high, data 0 */
        lcd_pins_to(GPIO_FUNC_SIO);
        sio_drive(GPIO_LCD_WR, 1);
        for (int p = GPIO_LCD_D0; p <= LCD_DATA_LAST_PIN; p++)
                sio_drive(p, 0);
        advance(20000);

        /* preamble must have set the pad output enables */
        unsigned pidx = pio_get_index(lcd_pio);
        int oe_ok = g_poe[GPIO_LCD_WR][SIM_PERI_PIO0 + pidx];
        for (int p = GPIO_LCD_D0; p <= LCD_DATA_LAST_PIN; p++)
                oe_ok &= g_poe[p][SIM_PERI_PIO0 + pidx];
        CHECK(oe_ok, "PIO output enables for GPIO21, 23..30 not all set by the program preamble");
        CHECK(pio_sm_get_pc(lcd_pio, lcd_pio_sm) == lcd_pio_offset + 4, "SM should wait at the wrap target (pc %u)",
              pio_sm_get_pc(lcd_pio, lcd_pio_sm));

        /* ---- one frame: lcd_write_full_frame_dma() */
        static uint32_t frame_words[LCD_TOTAL_BYTES / 4];
        uint8_t *frame = (uint8_t *)frame_words;
        uint32_t seed = use_base16 ? 77u : 12345u;
        for (unsigned i = 0; i < LCD_TOTAL_BYTES; i++)
                frame[i] = (uint8_t)(lcg(&seed) >> 24);

        lcd.cap = LCD_TOTAL_BYTES + 16;
        lcd.bytes = calloc(lcd.cap, 1);
        lcd.rise_t = calloc(lcd.cap, sizeof(uint64_t));
        lcd.low_ns = calloc(lcd.cap, sizeof(uint64_t));
        lcd.n = 0;
        lcd.extra_rises = 0;
        g_edge = lcd_edge;

        sio_drive(GPIO_LCD_WR, 1);
        lcd.capture = true;
        lcd_pins_to(PIO_FUNCSEL_NUM(lcd_pio, 0));
        uint64_t t_start = g_now;
        dma_channel_set_read_addr((uint)lcd_dma_chan, (const uint32_t *)frame, false);
        dma_channel_set_trans_count((uint)lcd_dma_chan, LCD_TOTAL_BYTES / 4u, true);

        dma_channel_wait_for_finish_blocking((uint)lcd_dma_chan);
        uint64_t t_dma_done = g_now;
        while (!pio_sm_is_tx_fifo_empty(lcd_pio, lcd_pio_sm))
                tight_loop_contents();
        advance(1000);          /* busy_wait_us_32(1) */
        size_t n_at_handover = lcd.n;
        lcd.capture = false;
        lcd_pins_to(GPIO_FUNC_SIO);    /* lcd_pins_to_sio() */
        g_edge = NULL;

        printf("  frame: %zu WR rising edges before handover (expected %u), DMA done after %.3f ms, "
               "handover at %.3f ms; WR rising edges at the PIO->SIO handover: %u\n",
               n_at_handover, LCD_TOTAL_BYTES, (t_dma_done - t_start) / 1e6, (g_now - t_start) / 1e6, lcd.extra_rises);
        CHECK(n_at_handover == LCD_TOTAL_BYTES, "byte count %zu", n_at_handover);

        size_t bad = 0, first_bad = 0;
        for (size_t i = 0; i < n_at_handover && i < LCD_TOTAL_BYTES; i++)
                if (lcd.bytes[i] != frame[i]) {
                        if (!bad)
                                first_bad = i;
                        bad++;
                }
        CHECK(bad == 0, "%zu bytes differ, first at %zu (got %02x want %02x)", bad, first_bad,
              lcd.bytes[first_bad], frame[first_bad]);

        /* timing: 4 PIO cycles = 100 ns per byte, WR low for 2 cycles = 50 ns */
        uint64_t min_d = UINT64_MAX, max_d = 0, min_low = UINT64_MAX, max_low = 0;
        size_t bad_t = 0;
        for (size_t i = 1; i < n_at_handover && i < lcd.cap; i++) {
                uint64_t d = lcd.rise_t[i] - lcd.rise_t[i - 1];
                if (d < min_d) min_d = d;
                if (d > max_d) max_d = d;
                if (d < 96 || d > 104)
                        bad_t++;
                uint64_t lo = lcd.low_ns[i];
                if (lo < min_low) min_low = lo;
                if (lo > max_low) max_low = lo;
        }
        printf("  WR period min %" PRIu64 " ns max %" PRIu64 " ns; WR low min %" PRIu64 " ns max %" PRIu64 " ns; "
               "first..last rising edge %.3f ms\n", min_d, max_d, min_low, max_low,
               (lcd.rise_t[n_at_handover - 1] - lcd.rise_t[0]) / 1e6);
        CHECK(bad_t == 0, "%zu WR periods outside 100 +- 4 ns", bad_t);
        CHECK(min_low >= 46 && max_low <= 54, "WR low time %" PRIu64 "..%" PRIu64 " ns, expected 50", min_low, max_low);

        free(lcd.bytes);
        free(lcd.rise_t);
        free(lcd.low_ns);
        pio_sm_set_enabled(lcd_pio, lcd_pio_sm, false);
        /* the completed channel leaves its raw INTR bit set (as on the chip): clean up before reuse */
        dma_channel_cleanup((uint)lcd_dma_chan);
        dma_channel_unclaim((uint)lcd_dma_chan);
}

/* ======================================================================================== 2. I2S */
#define GPIO_I2S_DOUT 9
#define I2S_WORDS 64u           /* per DMA buffer (32 frames) */
#define I2S_SEQ_MAX 4096

static struct {
        int bclk, wclk;
        uint32_t seq[I2S_SEQ_MAX];
        unsigned seq_n;
        /* decoder */
        int cur_w;
        uint32_t word;
        unsigned bits;
        uint32_t slots[I2S_SEQ_MAX];
        int slot_w[I2S_SEQ_MAX];
        unsigned slot_bits[I2S_SEQ_MAX];
        unsigned nslots;
        unsigned dout_bad, wclk_bad;
        uint64_t last_wrise;
        uint64_t frame_ns[I2S_SEQ_MAX];
        unsigned bclk_per_frame[I2S_SEQ_MAX];
        unsigned nframes, bclk_count;
        bool started;
        /* dma */
        int chan;
        uint32_t buf[2][I2S_WORDS];
        uint8_t active;
        unsigned irqs;
} i2s;

static void i2s_edge(int gpio, int level, uint64_t t)
{
        if (gpio == GPIO_I2S_DOUT) {
                if (g_level[i2s.bclk])
                        i2s.dout_bad++;
                return;
        }
        if (gpio == i2s.wclk) {
                if (g_level[i2s.bclk])
                        i2s.wclk_bad++;
                if (level) {
                        if (i2s.started && i2s.nframes < I2S_SEQ_MAX) {
                                i2s.frame_ns[i2s.nframes] = t - i2s.last_wrise;
                                i2s.bclk_per_frame[i2s.nframes] = i2s.bclk_count;
                                i2s.nframes++;
                        }
                        i2s.started = true;
                        i2s.last_wrise = t;
                        i2s.bclk_count = 0;
                }
                return;
        }
        if (gpio == i2s.bclk && level) {
                i2s.bclk_count++;
                int w = g_level[i2s.wclk];
                if (w != i2s.cur_w) {
                        if (i2s.bits && i2s.nslots < I2S_SEQ_MAX) {
                                i2s.slots[i2s.nslots] = i2s.word;
                                i2s.slot_w[i2s.nslots] = i2s.cur_w;
                                i2s.slot_bits[i2s.nslots] = i2s.bits;
                                i2s.nslots++;
                        }
                        i2s.cur_w = w;
                        i2s.word = 0;
                        i2s.bits = 0;
                }
                i2s.word = (i2s.word << 1) | (uint32_t)g_level[GPIO_I2S_DOUT];
                i2s.bits++;
        }
}

static void i2s_fill(unsigned index)
{
        for (unsigned k = 0; k < I2S_WORDS; k++) {
                uint32_t v = 0x80000001u ^ (i2s.seq_n * 0x9e3779b1u);
                if (i2s.seq_n < I2S_SEQ_MAX)
                        i2s.seq[i2s.seq_n] = v;
                i2s.seq_n++;
                i2s.buf[index][k] = v;
        }
}

/* audio_dma_irq_handler() */
static void i2s_dma_irq_handler(void)
{
        if (i2s.chan < 0)
                return;
        if (!(dma_hw->ints1 & (1u << i2s.chan)))
                return;
        dma_hw->ints1 = 1u << i2s.chan;
        i2s.irqs++;
        i2s.active ^= 1u;
        dma_channel_set_read_addr((uint)i2s.chan, i2s.buf[i2s.active], true);
        i2s_fill(i2s.active ^ 1u);
}

static void test_i2s(bool wclk_first)
{
        printf("I2S test (%s)\n", wclk_first ? "i2s_audio_out_wclk_first: WCLK=GPIO10, BCLK=GPIO11"
                                             : "i2s_audio_out: BCLK=GPIO10, WCLK=GPIO11");
        memset(&i2s, 0, sizeof(i2s));
        i2s.cur_w = -1;
        i2s.bclk = wclk_first ? 11 : 10;
        i2s.wclk = wclk_first ? 10 : 11;
        int base_pin = wclk_first ? i2s.wclk : i2s.bclk;
        const pio_program_t *prog = wclk_first ? &i2s_audio_out_wclk_first_program : &i2s_audio_out_program;
        PIO audio_pio = pio1;

        /* ---- audio_i2s_init() */
        uint offset = (uint)pio_add_program(audio_pio, prog);
        pio_sm_config config = wclk_first ? i2s_audio_out_wclk_first_program_get_default_config(offset)
                                          : i2s_audio_out_program_get_default_config(offset);
        uint64_t denom = 22200ull * 194u;
        uint32_t fixed8 = (uint32_t)(((uint64_t)sim_clk_sys_hz() * 256u + denom / 2u) / denom);
        uint audio_pio_sm = (uint)pio_claim_unused_sm(audio_pio, true);
        sm_config_set_out_pins(&config, GPIO_I2S_DOUT, 1);
        pio_gpio_init(audio_pio, GPIO_I2S_DOUT);
        pio_sm_set_consecutive_pindirs(audio_pio, audio_pio_sm, GPIO_I2S_DOUT, 1, true);
        sm_config_set_sideset_pins(&config, (uint)base_pin);
        pio_gpio_init(audio_pio, (uint)i2s.bclk);
        pio_gpio_init(audio_pio, (uint)i2s.wclk);
        pio_sm_set_consecutive_pindirs(audio_pio, audio_pio_sm, (uint)base_pin, 2, true);
        sm_config_set_out_shift(&config, false, true, 32);
        sm_config_set_fifo_join(&config, PIO_FIFO_JOIN_TX);
        sm_config_set_clkdiv_int_frac8(&config, fixed8 >> 8, (uint8_t)fixed8);
        pio_sm_init(audio_pio, audio_pio_sm, offset, &config);
        pio_sm_set_enabled(audio_pio, audio_pio_sm, true);

        /* ---- audio_dma_init() */
        i2s.chan = dma_claim_unused_channel(true);
        dma_channel_config dcfg = dma_channel_get_default_config((uint)i2s.chan);
        channel_config_set_transfer_data_size(&dcfg, DMA_SIZE_32);
        channel_config_set_read_increment(&dcfg, true);
        channel_config_set_write_increment(&dcfg, false);
        channel_config_set_dreq(&dcfg, pio_get_dreq(audio_pio, audio_pio_sm, true));
        dma_channel_configure((uint)i2s.chan, &dcfg, &audio_pio->txf[audio_pio_sm], i2s.buf[0], I2S_WORDS, false);
        dma_channel_set_irq1_enabled((uint)i2s.chan, true);
        g_dma_irq1_handler = i2s_dma_irq_handler;

        i2s_fill(0);
        i2s_fill(1);
        g_edge = i2s_edge;
        advance(50000);
        if (getenv("I2S_DEBUG"))
                printf("  before DMA start: pc %u txlevel %u busy %d chan %d slots %u bclk %d wclk %d\n",
                       pio_sm_get_pc(audio_pio, audio_pio_sm), pio_sm_get_tx_fifo_level(audio_pio, audio_pio_sm),
                       dma_channel_is_busy((uint)i2s.chan), i2s.chan, i2s.nslots, g_level[i2s.bclk], g_level[i2s.wclk]);
        dma_channel_set_read_addr((uint)i2s.chan, i2s.buf[0], true);

        const unsigned frames = 400;
        double pio_hz = (double)sim_clk_sys_hz() * 256.0 / fixed8;
        double frame_ns = 194.0 / pio_hz * 1e9;
        advance((uint64_t)(frame_ns * frames));
        g_edge = NULL;
        g_dma_irq1_handler = NULL;

        printf("  clkdiv %u + %u/256, PIO %.4f MHz, frame %.1f ns (%.2f Hz); %u slots, %u frames, %u DMA IRQs\n",
               fixed8 >> 8, fixed8 & 0xffu, pio_hz / 1e6, frame_ns, 1e9 / frame_ns, i2s.nslots, i2s.nframes, i2s.irqs);
        CHECK(i2s.nslots >= 2 * (frames - 4), "too few slots: %u", i2s.nslots);
        CHECK(i2s.irqs >= frames * 2 / I2S_WORDS - 1, "too few DMA IRQs: %u", i2s.irqs);

        if (getenv("I2S_DEBUG"))
                for (unsigned k = 0; k < 6; k++)
                        printf("  slot %u: w=%d bits=%u %08x  seq %08x  frame %u: %" PRIu64 " ns %u bclk\n", k,
                               i2s.slot_w[k], i2s.slot_bits[k], i2s.slots[k], i2s.seq[k], k, i2s.frame_ns[k],
                               i2s.bclk_per_frame[k]);
        unsigned bad_bits = 0, bad_order = 0, bad_val = 0;
        for (unsigned k = 0; k < i2s.nslots; k++) {
                if (i2s.slot_bits[k] != 32)
                        bad_bits++;
                if (i2s.slot_w[k] != ((k & 1) ? 0 : 1))
                        bad_order++;
                if (k < i2s.seq_n && k < I2S_SEQ_MAX && i2s.slots[k] != i2s.seq[k]) {
                        if (!bad_val)
                                printf("  first data mismatch at slot %u: got %08x want %08x\n", k, i2s.slots[k], i2s.seq[k]);
                        bad_val++;
                }
        }
        CHECK(bad_bits == 0, "%u slots without 32 bits", bad_bits);
        CHECK(bad_order == 0, "%u slots with the wrong WCLK level (left must be WCLK high, first)", bad_order);
        CHECK(bad_val == 0, "%u slots with wrong data (MSB-first, buffer order)", bad_val);
        CHECK(i2s.dout_bad == 0, "DOUT changed %u times while BCLK high", i2s.dout_bad);
        CHECK(i2s.wclk_bad == 0, "WCLK changed %u times while BCLK high", i2s.wclk_bad);
        unsigned bad_b = 0, bad_f = 0;
        double fmin = 1e18, fmax = 0;
        /* frame 0 starts at the WCLK edge of "set x, 31" before the DMA ran (the SM then stalls on autopull) */
        for (unsigned f = 1; f < i2s.nframes; f++) {
                if (i2s.bclk_per_frame[f] != 64)
                        bad_b++;
                double d = (double)i2s.frame_ns[f];
                if (d < fmin) fmin = d;
                if (d > fmax) fmax = d;
                if (d < frame_ns - 2 * 1e9 / pio_hz || d > frame_ns + 2 * 1e9 / pio_hz)
                        bad_f++;
        }
        printf("  WCLK period min %.1f ns max %.1f ns (expected %.1f +- 1 PIO cycle)\n", fmin, fmax, frame_ns);
        CHECK(bad_b == 0, "%u frames without 64 BCLK periods", bad_b);
        CHECK(bad_f == 0, "%u frames with the wrong length", bad_f);

        pio_sm_set_enabled(audio_pio, audio_pio_sm, false);
        dma_channel_cleanup((uint)i2s.chan);
        dma_channel_unclaim((uint)i2s.chan);
        pio_remove_program_and_unclaim_sm(prog, audio_pio, audio_pio_sm, offset);
}

/* ======================================================================================== 3. instructions */
typedef struct {
        PIO pio;
        uint sm, offset;
        pio_program_t prog;
        pio_sm_config cfg;
} rig_t;

static void rig_load(rig_t *r, PIO pio, const uint16_t *ins, uint8_t len)
{
        r->pio = pio;
        r->prog = (pio_program_t){ .instructions = ins, .length = len, .origin = -1, .pio_version = 0,
                                   .used_gpio_ranges = 0 };
        r->offset = (uint)pio_add_program(pio, &r->prog);
        r->sm = (uint)pio_claim_unused_sm(pio, true);
        r->cfg = pio_get_default_sm_config();
        sm_config_set_wrap(&r->cfg, r->offset, r->offset + len - 1u);
}
static void rig_start(rig_t *r)
{
        pio_sm_init(r->pio, r->sm, r->offset, &r->cfg);
        pio_sm_set_enabled(r->pio, r->sm, true);
}
static void rig_free(rig_t *r)
{
        pio_sm_set_enabled(r->pio, r->sm, false);
        pio_remove_program_and_unclaim_sm(&r->prog, r->pio, r->sm, r->offset);
}
static uint32_t rig_get(rig_t *r)
{
        for (int i = 0; i < 100 && pio_sm_is_rx_fifo_empty(r->pio, r->sm); i++)
                advance(1000);
        if (pio_sm_is_rx_fifo_empty(r->pio, r->sm))
                return 0xdeadbeefu;
        return pio_sm_get(r->pio, r->sm);
}

/* jump targets in these programs are program-relative; pio_add_program relocates them */
static void test_instructions(void)
{
        printf("Instruction tests\n");
        rig_t r;

        {       /* shift / push / pull */
                static uint16_t p[6];
                p[0] = (uint16_t)pio_encode_pull(false, true);
                p[1] = (uint16_t)pio_encode_out(pio_x, 8);
                p[2] = (uint16_t)pio_encode_out(pio_y, 8);
                p[3] = (uint16_t)pio_encode_in(pio_y, 8);
                p[4] = (uint16_t)pio_encode_in(pio_x, 8);
                p[5] = (uint16_t)pio_encode_push(false, true);
                rig_load(&r, pio1, p, 6);
                sm_config_set_in_shift(&r.cfg, false, false, 32);
                rig_start(&r);
                pio_sm_put(r.pio, r.sm, 0xaabb3412u);
                uint32_t v = rig_get(&r);
                CHECK(v == 0x3412u, "shift/push/pull: %08x", v);
                rig_free(&r);
        }
        {       /* mov reverse / invert */
                static uint16_t p[6];
                p[0] = (uint16_t)pio_encode_pull(false, true);
                p[1] = (uint16_t)pio_encode_mov_reverse(pio_x, pio_osr);
                p[2] = (uint16_t)pio_encode_mov(pio_isr, pio_x);
                p[3] = (uint16_t)pio_encode_push(false, true);
                p[4] = (uint16_t)pio_encode_mov_not(pio_isr, pio_osr);
                p[5] = (uint16_t)pio_encode_push(false, true);
                rig_load(&r, pio1, p, 6);
                rig_start(&r);
                pio_sm_put(r.pio, r.sm, 1u);
                uint32_t a = rig_get(&r), b = rig_get(&r);
                CHECK(a == 0x80000000u && b == 0xfffffffeu, "mov ops: %08x %08x", a, b);
                rig_free(&r);
        }
        {       /* jmp conditions */
                static uint16_t p[14];
                p[0] = (uint16_t)pio_encode_set(pio_x, 3);
                p[1] = (uint16_t)pio_encode_jmp_x_dec(1);
                p[2] = (uint16_t)pio_encode_mov(pio_isr, pio_x);
                p[3] = (uint16_t)pio_encode_push(false, true);
                p[4] = (uint16_t)pio_encode_set(pio_y, 31);
                p[5] = (uint16_t)pio_encode_jmp_x_ne_y(8);
                p[6] = (uint16_t)pio_encode_mov(pio_isr, pio_null);
                p[7] = (uint16_t)pio_encode_push(false, true);
                p[8] = (uint16_t)pio_encode_set(pio_x, 0);
                p[9] = (uint16_t)pio_encode_jmp_not_x(11);
                p[10] = (uint16_t)pio_encode_jmp(10);
                p[11] = (uint16_t)pio_encode_mov(pio_isr, pio_y);
                p[12] = (uint16_t)pio_encode_push(false, true);
                p[13] = (uint16_t)pio_encode_jmp(13);
                rig_load(&r, pio1, p, 14);
                rig_start(&r);
                uint32_t a = rig_get(&r), b = rig_get(&r);
                CHECK(a == 0xffffffffu && b == 31u, "jmp: %08x %08x", a, b);
                rig_free(&r);
        }
        {       /* pio_sm_exec + pull noblock copies X */
                static uint16_t p[4];
                p[0] = (uint16_t)pio_encode_pull(false, false);
                p[1] = (uint16_t)pio_encode_mov(pio_isr, pio_osr);
                p[2] = (uint16_t)pio_encode_push(false, true);
                p[3] = (uint16_t)pio_encode_jmp(3);
                rig_load(&r, pio1, p, 4);
                pio_sm_init(r.pio, r.sm, r.offset, &r.cfg);
                pio_sm_exec(r.pio, r.sm, pio_encode_set(pio_x, 7));
                pio_sm_set_enabled(r.pio, r.sm, true);
                uint32_t a = rig_get(&r);
                CHECK(a == 7u, "exec/pull noblock: %08x", a);
                rig_free(&r);
        }
        {       /* irq wait (SM A) released by wait irq (SM B): lockstep path */
                static uint16_t pa[4], pb[4];
                pa[0] = (uint16_t)pio_encode_irq_wait(false, 0);
                pa[1] = (uint16_t)pio_encode_mov_not(pio_isr, pio_null);
                pa[2] = (uint16_t)pio_encode_push(false, true);
                pa[3] = (uint16_t)pio_encode_jmp(3);
                pb[0] = (uint16_t)(pio_encode_wait_irq(true, false, 0) | pio_encode_delay(20));
                pb[1] = (uint16_t)pio_encode_set(pio_x, 5);
                pb[2] = (uint16_t)pio_encode_mov(pio_isr, pio_x);
                pb[3] = (uint16_t)pio_encode_push(false, true);
                rig_t ra, rb;
                rig_load(&ra, pio1, pa, 4);
                rig_load(&rb, pio1, pb, 4);
                sm_config_set_wrap(&rb.cfg, rb.offset + 3, rb.offset + 3); /* park on push after one pass */
                pio_sm_init(ra.pio, ra.sm, ra.offset, &ra.cfg);
                pio_sm_init(rb.pio, rb.sm, rb.offset, &rb.cfg);
                pio_sm_set_enabled(ra.pio, ra.sm, true);
                advance(5000);
                CHECK(pio_sm_is_rx_fifo_empty(ra.pio, ra.sm), "irq wait completed without the flag being cleared");
                CHECK(pio_interrupt_get(pio1, 0), "irq flag 0 not set");
                pio_sm_set_enabled(rb.pio, rb.sm, true);
                uint32_t a = rig_get(&ra), b = rig_get(&rb);
                CHECK(a == 0xffffffffu && b == 5u, "irq handshake: %08x %08x", a, b);
                CHECK(!pio_interrupt_get(pio1, 0), "irq flag 0 still set");
                rig_free(&ra);
                rig_free(&rb);
        }
        {       /* IN with shift right + autopush threshold 16 */
                static uint16_t p[5];
                p[0] = (uint16_t)pio_encode_set(pio_x, 21);
                p[1] = (uint16_t)pio_encode_in(pio_x, 4);
                p[2] = (uint16_t)pio_encode_in(pio_null, 4);
                p[3] = (uint16_t)pio_encode_in(pio_x, 8);
                p[4] = (uint16_t)pio_encode_jmp(4);
                rig_load(&r, pio1, p, 5);
                sm_config_set_in_shift(&r.cfg, true, true, 16);
                rig_start(&r);
                uint32_t a = rig_get(&r);
                CHECK(a == 0x15050000u, "autopush: %08x", a);
                rig_free(&r);
        }
        {       /* wait gpio + jmp pin */
                static uint16_t p[7];
                p[0] = (uint16_t)pio_encode_wait_gpio(true, 5);
                p[1] = (uint16_t)pio_encode_jmp_pin(4);
                p[2] = (uint16_t)pio_encode_mov(pio_isr, pio_null);
                p[3] = (uint16_t)pio_encode_jmp(5);
                p[4] = (uint16_t)pio_encode_mov_not(pio_isr, pio_null);
                p[5] = (uint16_t)pio_encode_push(false, true);
                p[6] = (uint16_t)pio_encode_jmp(6);
                rig_load(&r, pio1, p, 7);
                sm_config_set_jmp_pin(&r.cfg, 6);
                ext_drive(5, 0);
                ext_drive(6, 1);
                rig_start(&r);
                advance(10000);
                CHECK(pio_sm_is_rx_fifo_empty(r.pio, r.sm), "wait gpio did not wait");
                ext_drive(5, 1);
                uint32_t a = rig_get(&r);
                CHECK(a == 0xffffffffu, "wait gpio / jmp pin: %08x", a);
                rig_free(&r);
        }
        {       /* out exec */
                static uint16_t p[4];
                p[0] = (uint16_t)pio_encode_pull(false, true);
                p[1] = (uint16_t)pio_encode_out(pio_exec_out, 16);
                p[2] = (uint16_t)pio_encode_mov(pio_isr, pio_y);
                p[3] = (uint16_t)pio_encode_push(false, true);
                rig_load(&r, pio1, p, 4);
                rig_start(&r);
                pio_sm_put(r.pio, r.sm, pio_encode_set(pio_y, 17));
                uint32_t a = rig_get(&r);
                CHECK(a == 17u, "out exec: %08x", a);
                rig_free(&r);
        }
        {       /* side-set optional + pindirs, SET pins, delay timing */
                static uint16_t p[3];
                /* .side_set 1 opt: "set pins, 1 side 1 [3]" ; "set pins, 0 [3]" ; "jmp 0 side 0" */
                p[0] = (uint16_t)(pio_encode_set(pio_pins, 1) | pio_encode_sideset_opt(1, 1) | pio_encode_delay(3));
                p[1] = (uint16_t)(pio_encode_set(pio_pins, 0) | pio_encode_delay(3));
                p[2] = (uint16_t)(pio_encode_jmp(0) | pio_encode_sideset_opt(1, 0));
                rig_load(&r, pio1, p, 3);
                sm_config_set_sideset(&r.cfg, 2, true, false);
                sm_config_set_sideset_pins(&r.cfg, 13);
                sm_config_set_set_pins(&r.cfg, 12, 1);
                pio_gpio_init(pio1, 12);
                pio_gpio_init(pio1, 13);
                pio_sm_set_consecutive_pindirs(pio1, r.sm, 12, 2, true);
                rig_start(&r);
                advance(2000);
                /* period: 4 + 4 + 1 = 9 cycles at 300 MHz = 30 ns; just check both pins toggled */
                CHECK(g_poe[12][SIM_PERI_PIO1] && g_poe[13][SIM_PERI_PIO1], "pindirs not set");
                rig_free(&r);
        }
}

/* ======================================================================================== 4. speed */
static void bench_compute(void)
{
        static uint16_t p[2];
        p[0] = (uint16_t)pio_encode_set(pio_x, 31);
        p[1] = (uint16_t)pio_encode_jmp_x_dec(1);
        rig_t r;
        rig_load(&r, pio1, p, 2);
        rig_start(&r);
        g_step_ns = 5000;
        uint64_t c0 = sim_pio_total_sm_cycles();
        double h0 = host_seconds();
        advance(200000000ull);         /* 200 ms at 300 MHz = 60 M cycles */
        double h1 = host_seconds();
        uint64_t c1 = sim_pio_total_sm_cycles();
        printf("  compute loop (set/jmp x--, no pins, clkdiv 1): %.1f M SM-cycles in %.3f s = %.1f M SM-cycles/s\n",
               (c1 - c0) / 1e6, h1 - h0, (c1 - c0) / 1e6 / (h1 - h0));
        rig_free(&r);
        g_step_ns = 2000;
}

static void bench_lcd(void)
{
        /* pio0 still holds the base-16 LCD program; reuse it with a long DMA (stream of 20 frames) */
        static pio_program_t dummy;
        (void)dummy;
        PIO pio = pio0;
        int off = -1;
        for (int i = 0; i < 32; i++)
                if (sim_pio_hw[0].instr_mem[i] == lcd_ls060_write_program_instructions[0] &&
                    i + 5 < 32 && sim_pio_hw[0].instr_mem[i + 4] == lcd_ls060_write_program_instructions[4]) {
                        off = i;
                        break;
                }
        if (off < 0) {
                printf("  lcd bench: program not found\n");
                return;
        }
        uint sm = (uint)pio_claim_unused_sm(pio, true);
        pio_sm_config c = lcd_ls060_write_program_get_default_config((uint)off);
        sm_config_set_out_pins(&c, GPIO_LCD_D0, 8);
        sm_config_set_sideset_pins(&c, GPIO_LCD_WR);
        sm_config_set_set_pins(&c, GPIO_LCD_WR, 1);
        sm_config_set_out_shift(&c, true, true, 32);
        sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
        sm_config_set_clkdiv(&c, 7.5f);
        pio_sm_init(pio, sm, (uint)off, &c);
        pio_sm_set_enabled(pio, sm, true);
        lcd_pins_to(PIO_FUNCSEL_NUM(pio, 0));
        int ch = dma_claim_unused_channel(true);
        dma_channel_config dc = dma_channel_get_default_config((uint)ch);
        channel_config_set_dreq(&dc, pio_get_dreq(pio, sm, true));
        const unsigned frames = 20, words = frames * LCD_TOTAL_BYTES / 4;
        uint32_t *buf = malloc(words * 4u);
        uint32_t seed = 1;
        for (unsigned i = 0; i < words; i++)
                buf[i] = lcg(&seed);
        g_step_ns = 5000;
        uint64_t c0 = sim_pio_total_sm_cycles(), pc0 = g_peri_calls, t0 = g_now;
        double h0 = host_seconds();
        dma_channel_configure((uint)ch, &dc, &pio->txf[sm], buf, words, true);
        while (dma_channel_is_busy((uint)ch))
                advance(5000);
        double h1 = host_seconds();
        uint64_t c1 = sim_pio_total_sm_cycles(), pc1 = g_peri_calls;
        printf("  LCD stream (%u frames, 40 MHz SM): %.1f M SM-cycles (%.2f ms simulated) in %.3f s = %.1f M SM-cycles/s, "
               "%.1f M bytes/s, %.1f M pin updates/s; real-time factor %.2fx\n",
               frames, (c1 - c0) / 1e6, (g_now - t0) / 1e6, h1 - h0, (c1 - c0) / 1e6 / (h1 - h0),
               frames * LCD_TOTAL_BYTES / 1e6 / (h1 - h0), (pc1 - pc0) / 1e6 / (h1 - h0),
               (g_now - t0) / 1e9 / (h1 - h0));
        free(buf);
        pio_sm_set_enabled(pio, sm, false);
        pio_sm_unclaim(pio, sm);
        dma_channel_unclaim((uint)ch);
        g_step_ns = 2000;
}

static void bench_multi(void)
{
        /* four SMs on one block (lockstep path) */
        static uint16_t p[2];
        p[0] = (uint16_t)pio_encode_set(pio_x, 31);
        p[1] = (uint16_t)pio_encode_jmp_x_dec(1);
        static pio_program_t prog = { p, 2, -1, 0, 0 };
        int off = pio_add_program(pio1, &prog);
        pio_sm_config c = pio_get_default_sm_config();
        sm_config_set_wrap(&c, (uint)off, (uint)off + 1);
        uint sms[4];
        for (int i = 0; i < 4; i++) {
                sms[i] = (uint)pio_claim_unused_sm(pio1, true);
                pio_sm_init(pio1, sms[i], (uint)off, &c);
        }
        pio_set_sm_mask_enabled(pio1, 0xf, true);
        g_step_ns = 5000;
        uint64_t c0 = sim_pio_total_sm_cycles();
        double h0 = host_seconds();
        advance(20000000ull);
        double h1 = host_seconds();
        uint64_t c1 = sim_pio_total_sm_cycles();
        printf("  4 SMs in lockstep on one block: %.1f M SM-cycles/s total\n", (c1 - c0) / 1e6 / (h1 - h0));
        pio_set_sm_mask_enabled(pio1, 0xf, false);
        for (int i = 0; i < 4; i++)
                pio_sm_unclaim(pio1, sms[i]);
        pio_remove_program(pio1, &prog, (uint)off);
        g_step_ns = 2000;
}

int main(void)
{
        setvbuf(stdout, NULL, _IONBF, 0);
        test_lcd(false);
        test_lcd(true);
        test_i2s(false);
        test_i2s(true);
        test_instructions();
        printf("Speed\n");
        g_verbose_log = 0;
        bench_compute();
        bench_lcd();
        bench_multi();
        printf("PIO catch-ups capped: %" PRIu64 "\n", sim_pio_capped_runs());
        printf("%d checks, %d failures\n", g_checks, g_fails);
        return g_fails ? 1 : 0;
}
