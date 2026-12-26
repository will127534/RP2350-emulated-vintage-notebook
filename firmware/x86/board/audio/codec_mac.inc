/* Made by take.py out of the Mac firmware's src/audio.c, line for line. Do not edit here. */

#define AUDIO_I2C_PORT                   i2c0
#define AUDIO_I2C_BAUD_HZ                100000u
#define AUDIO_I2C_TIMEOUT_US             2000u
#if defined(VINTAGE_NOTEBOOK_RP2350B)
#include "trackpad.h"
#define CODEC_BUS_CLAIM()                trackpad_bus_claim()    /* the trackpad is on the same I2C bus */
#else
#define CODEC_BUS_CLAIM()                ((void)0)
#endif
#define AUDIO_CODEC_ADDR_MIN             0x18u
#define AUDIO_CODEC_ADDR_MAX             0x1bu

#define AUDIO_TARGET_MCLK_HZ             15000000u
/* 8192 samples = 0.37 s at the Mac's 22.25 kHz (16384 until 2026-12-21). Playback keeps about two Mac frames
 * (740 samples) in it; the largest burst is the 0.25 s the emulator may catch up at once (5550). The other 16 KB of
 * on-chip memory went to the USB device side. */
#define AUDIO_RING_SAMPLES               8192u
#define AUDIO_RING_MASK                  (AUDIO_RING_SAMPLES - 1u)
#define AUDIO_DMA_FRAMES                 256u
#define AUDIO_DMA_WORDS                  (AUDIO_DMA_FRAMES * 2u)
#define AUDIO_I2S_CYCLES_PER_FRAME       194u
#define AUDIO_VIA_TIMER_CLOCK_HZ         783360u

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
#define MAC_SOUND_INTERLEAVE_BYTES       2u
#define AUDIO_GUEST_ACTIVE_NONMID_MIN    16u
#define AUDIO_GUEST_ACTIVE_ABSDEV_MIN    512u
#define AUDIO_GUEST_ACTIVE_TRANSITIONS_MIN 8u
#define AUDIO_GUEST_SILENCE_STOP_VBLS    4u
#define AUDIO_GUEST_STALE_STOP_VBLS      8u
#define AUDIO_GUEST_TIMER_ONLY_HOLD_VBLS 4u
#define AUDIO_TEST_TONE_AMPLITUDE        28000
#define AUDIO_TEST_RAMP_SAMPLES          64u
#define AUDIO_TEST_NOTE_MS               180u
#define AUDIO_TEST_GAP_MS                40u
#define AUDIO_TEST_DO_HZ                 523u
#define AUDIO_TEST_RE_HZ                 587u
#define AUDIO_TEST_MI_HZ                 659u
#define AUDIO_GUEST_RING_LOW_WATER       (MAC_SOUND_FRAME_SAMPLES)
#define AUDIO_GUEST_RING_TARGET          (MAC_SOUND_FRAME_SAMPLES * 2u)
#define AUDIO_RING_CUSHION               ((MAC_SOUND_FRAME_SAMPLES * 5u) / 2u)   /* 925 samples = 42 ms held back */
/* Guest-rendered 8-bit PCM alerts come out far quieter than the
 * board's startup test tone. Boost only the live guest sampled-audio
 * path so System 7 alert timbres remain audible on hardware.
 */
#define AUDIO_GUEST_PCM_GAIN             4

#define AIC_PAGECTL                      0u
#define AIC_RESET                        1u
#define AIC_CLKMUX                       4u
#define AIC_PLLPR                        5u
#define AIC_PLLJ                         6u
#define AIC_PLLDMSB                      7u
#define AIC_PLLDLSB                      8u
#define AIC_NDAC                         11u
#define AIC_MDAC                         12u
#define AIC_DOSRMSB                      13u
#define AIC_DOSRLSB                      14u
#define AIC_IFACE1                       27u
#define AIC_INT1CTRL                     48u
#define AIC_GPIO1CTRL                    51u
#define AIC_DACFLAG1                     37u
#define AIC_HPPOP                        33u
#define AIC_OUTPGA_RAMP                  34u
#define AIC_HPDRIVER                     31u
#define AIC_SPKAMP                       32u
#define AIC_DACMIXERROUTE                35u
#define AIC_LANALOGHPL                   36u
#define AIC_RANALOGHPR                   37u
#define AIC_LANALOGSPL                   38u
#define AIC_HPLGAIN                      40u
#define AIC_HPRGAIN                      41u
#define AIC_SPLGAIN                      42u
#define AIC_DACSETUP                     63u
#define AIC_DACMUTE                      64u
#define AIC_LDACVOL                      65u
#define AIC_RDACVOL                      66u
#define AIC_VOLMICDET                    116u
#define AIC_BEEP_L                       71u
#define AIC_BEEP_R                       72u
#define AIC_BEEP_LEN_MSB                 73u
#define AIC_BEEP_LEN_MID                 74u
#define AIC_BEEP_LEN_LSB                 75u
#define AIC_BEEP_SIN_MSB                 76u
#define AIC_BEEP_SIN_LSB                 77u
#define AIC_BEEP_COS_MSB                 78u
#define AIC_BEEP_COS_LSB                 79u
#define AIC_PM_MASK                      0x80u
/* Notebook speaker path (see codec_init and codec_speaker_watch). */
/* route on, -3 dB (Table 7-38 value 6). -1.5 dB (value 3) keeps the codec's peak current at its 4 ohm figure with the
 * 3.4 ohm pair, but that was worked out for a sine: a full-scale square wave (the PowerBook's Simple Beep, its chime)
 * at -1.5 dB is 2.7 V, 0.93 W in each 8 ohm speaker, and they are 0.7 W parts. At -3 dB it is 2.3 V, 0.66 W.
 * (2026-12-23, after the second board's speaker output went dead under the first PowerBook sound build; whether the
 * level did that is not known.) */
#define AIC_LANALOGSPL_CAPPED            0x86u
#define AIC_SPKAMP_ON                    0x86u   /* D7 power up, D5-D1 = 00011 (Table 7-148) */
#define AIC_SPKAMP_OFF                   0x06u   /* D7 power down, D5-D1 = 00011 */
#define AIC_SPKAMP_SHORT                 0x01u   /* D0: short circuit detected (read only) */
#define SPK_WATCH_INTERVAL_US            (250u * 1000u)
#define SPK_MAX_STAGE_RESETS             3u      /* SLAS667C: more than three resets in a row not recommended */

static uint8_t codec_addr;
static uint8_t codec_page = 0xffu;
static const char *codec_error_step;
static uint8_t codec_error_page;
static uint8_t codec_error_reg;
static int codec_error_rc;
static bool codec_ready;
#if defined(VINTAGE_NOTEBOOK_RP2350B)
static bool codec_plug_detect_init(void);
#endif
static bool audio_ready;
static bool audio_dma_started;
static bool audio_late_diag_pending;
static bool audio_startup_tone_pending;
static volatile uint8_t audio_debug_stage;
static volatile uint32_t audio_fault_code;
static volatile uint32_t audio_fault_lr;
static uint32_t audio_dropped_samples;
static uint32_t audio_underruns;
volatile uint32_t audio_ring_dry;       /* times the output ran out of samples in the middle of a sound (debugger) */
static uint32_t audio_dma_irq_count;
static uint32_t audio_guest_enable_edges;
static uint32_t audio_guest_activation_edges;
static uint32_t audio_guest_deactivation_edges;
static volatile uint8_t audio_status_dacflag1;
static volatile uint8_t audio_status_irq44;
static volatile uint8_t audio_status_hpdrv;
static volatile uint8_t audio_status_spkamp;
static volatile uint8_t audio_i2c_trace_op;
static volatile uint8_t audio_i2c_trace_page;
static volatile uint8_t audio_i2c_trace_reg;
static volatile int16_t audio_i2c_trace_rc;
static volatile uint8_t audio_hp_wait_last_dacflag;
static volatile uint8_t audio_hp_wait_last_irq44;
static volatile uint8_t audio_hp_wait_last_hpdrv;
static volatile uint8_t audio_hp_wait_last_spkamp;
static volatile uint32_t audio_hp_wait_loops;
static volatile uint32_t audio_hp_wait_result;
static absolute_time_t audio_last_log;
static absolute_time_t audio_ready_at;
#if defined(VINTAGE_NOTEBOOK_RP2350B)
static absolute_time_t spk_watch_last;
static uint8_t spk_stage_resets;
static bool spk_left_off;
#endif
static uint32_t audio_mclk_actual_hz;
static int audio_last_guest_enabled = -1;
static int audio_last_guest_page2 = -1;
static int audio_last_guest_volume = -1;
static int audio_last_guest_buffer_active = -1;
static int audio_last_guest_lane = -1;
static int audio_last_guest_effective = -1;
static int audio_last_guest_running = -1;
static int audio_last_guest_changed = -1;
static int audio_last_guest_non_mid = -1;
static int audio_last_guest_absdev = -1;
static int audio_last_guest_pb7_timer = -1;
static int audio_last_guest_pb7_square = -1;
static int audio_last_guest_acr = -1;
static int audio_last_guest_ddrb = -1;
static int audio_last_guest_rb = -1;
static int audio_last_guest_ier = -1;
static int audio_last_guest_ifr = -1;
static int audio_last_guest_pb7_level_sampled = -1;
static uint32_t audio_last_guest_pb7_edges;
static uint32_t audio_last_guest_buffer_sig;
static uint32_t audio_last_guest_even_sig;
static uint32_t audio_last_guest_odd_sig;
static uint16_t audio_last_guest_t1_latch = 0xffffu;
static uint32_t audio_last_guest_timer_writes;
static uint32_t audio_last_guest_timer_reads;
static uint32_t audio_last_guest_t1_services;
static uint8_t audio_guest_byte_lane;
static uint32_t audio_guest_prev_even_sig = 2166136261u;
static uint32_t audio_guest_prev_odd_sig = 2166136261u;
static bool audio_guest_running;
static uint32_t audio_guest_silence_vbls;
static uint32_t audio_guest_stale_vbls;
static uint32_t audio_guest_timer_vbls;
static int audio_guest_prev_page2 = -1;
static int audio_guest_prev_lane = -1;
static uint32_t audio_guest_prev_sig;
static uint32_t audio_guest_pb7_cycle_remainder;
static uint32_t audio_guest_pb7_cycles_until_edge;
static uint16_t audio_guest_pb7_last_latch;
static int audio_guest_pb7_last_mode = -1;
static int audio_guest_pb7_level = 1;
static const bool audio_guest_trace = false;
static const bool audio_runtime_diag = false;
static uint32_t audio_last_pcm_sig = 2166136261u;
static uint32_t audio_last_pcm_abs;
static int16_t audio_last_pcm_min;
static int16_t audio_last_pcm_max;
static uint32_t audio_last_dma_sig = 2166136261u;
static uint32_t audio_last_dma_abs;
static int16_t audio_last_dma_min;
static int16_t audio_last_dma_max;
static uint32_t audio_last_dma_nonzero;
static uint32_t audio_i2s_clkdiv_fixed8;
static uint32_t audio_i2s_target_millihz;
static uint32_t audio_i2s_actual_millihz;
static uint32_t audio_dma_nonzero_fills;
static uint32_t audio_dma_sig_changes;
static uint32_t audio_dma_prev_active_sig = 2166136261u;
static const struct alert_compat_sound *audio_alert_sound;
static uint32_t audio_alert_pos;

static PIO audio_pio = pio1;
static uint audio_pio_sm;
static int audio_dma_chan = -1;
static uint8_t audio_dma_active_buf;
static uint32_t audio_dma_buf[2][AUDIO_DMA_WORDS];

static bool codec_write_reg(uint8_t page, uint8_t reg, uint8_t value);
static bool codec_read_reg(uint8_t page, uint8_t reg, uint8_t *value);

static bool codec_fail(const char *step, uint8_t page, uint8_t reg, int rc)
{
        codec_error_step = step;
        codec_error_page = page;
        codec_error_reg = reg;
        codec_error_rc = rc;
        return false;
}

static bool codec_select_page(uint8_t page)
{
        uint8_t buf[2];
        int rc;

        if (codec_page == page)
                return true;

        audio_i2c_trace_op = 1;
        audio_i2c_trace_page = page;
        audio_i2c_trace_reg = AIC_PAGECTL;
        audio_i2c_trace_rc = 0x7fff;
        buf[0] = AIC_PAGECTL;
        buf[1] = page;
        rc = i2c_write_timeout_us(AUDIO_I2C_PORT, codec_addr, buf, sizeof(buf), false,
                                  AUDIO_I2C_TIMEOUT_US);
        audio_i2c_trace_op = 2;
        audio_i2c_trace_rc = (int16_t)rc;
        if (rc != (int)sizeof(buf))
                return codec_fail("set-page", 0xffu, AIC_PAGECTL, rc);

        codec_page = page;
        return true;
}

static bool codec_write_reg(uint8_t page, uint8_t reg, uint8_t value)
{
        uint8_t buf[2];
        int rc;

        CODEC_BUS_CLAIM();

        if (!codec_select_page(page))
                return false;

        audio_i2c_trace_op = 3;
        audio_i2c_trace_page = page;
        audio_i2c_trace_reg = reg;
        audio_i2c_trace_rc = 0x7fff;
        buf[0] = reg;
        buf[1] = value;
        rc = i2c_write_timeout_us(AUDIO_I2C_PORT, codec_addr, buf, sizeof(buf), false,
                                  AUDIO_I2C_TIMEOUT_US);
        audio_i2c_trace_op = 4;
        audio_i2c_trace_rc = (int16_t)rc;
        if (rc != (int)sizeof(buf))
                return codec_fail("write", page, reg, rc);

        return true;
}

static bool codec_read_reg(uint8_t page, uint8_t reg, uint8_t *value)
{
        int rc;

        CODEC_BUS_CLAIM();

        if (!codec_select_page(page))
                return false;

        rc = i2c_write_timeout_us(AUDIO_I2C_PORT, codec_addr, &reg, 1, true,
                                  AUDIO_I2C_TIMEOUT_US);
        if (rc != 1)
                return codec_fail("read-addr", page, reg, rc);

        rc = i2c_read_timeout_us(AUDIO_I2C_PORT, codec_addr, value, 1, false,
                                 AUDIO_I2C_TIMEOUT_US);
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
                if (codec_read_reg(0, AIC_PAGECTL, &value)) {
                        return true;
                }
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

        pll_k_x10000 = (((uint64_t)pll_clk_hz) * 10000u + (audio_mclk_actual_hz / 2u)) /
                       audio_mclk_actual_hz;
        pll_j = (uint8_t)(pll_k_x10000 / 10000u);
        pll_d = (uint16_t)(pll_k_x10000 % 10000u);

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
            /* SLAS667C 7.3.11.1: with CODEC_CLKIN from the PLL, the PLL is powered up first (and down last). */
            !codec_write_reg(0, AIC_PLLPR, AIC_PM_MASK | ((CODEC_PLL_P & 0x7u) << 4) |
                                         (CODEC_PLL_R & 0x0fu))) {
                return false;
        }

        busy_wait_ms(10);               /* PLL lock */
        if (!codec_write_reg(0, AIC_NDAC, AIC_PM_MASK | CODEC_NDAC_DIV) ||
            !codec_write_reg(0, AIC_MDAC, AIC_PM_MASK | CODEC_MDAC_DIV)) {
                return false;
        }
        return true;
}

static bool codec_init(void)
{
        codec_error_step = "none";
        codec_error_page = 0xffu;
        codec_error_reg = 0xffu;
        codec_error_rc = 0;
        codec_page = 0xffu;

        if (!codec_write_reg(0, AIC_RESET, 0x01u))
                return false;

        busy_wait_ms(2);
        codec_page = 0xffu;

#if defined(VINTAGE_NOTEBOOK_RP2350B)
        /* SLAS667C 7.3.12 / Table 7-169: the delay timer (HP power-up, debounce, INT pulse) wants MCLK / n
         * close to 1 MHz; reset value is MCLK / 1 = 15 MHz here. 0x80 | 15 -> MCLK / 15 = 1.0 MHz. */
        if (!codec_write_reg(3, 16u, 0x80u | 15u))
                return false;
#endif

        audio_debug_raw("Audio codec rate cfg\n");
        audio_debug_stage = 4;
        if (!codec_write_reg(0, AIC_IFACE1, 0xf0u) ||
            !codec_apply_sample_rate(AUDIO_SAMPLE_RATE_HZ) ||
            !codec_write_reg(0, AIC_INT1CTRL, 0x09u) ||
            !codec_write_reg(0, AIC_GPIO1CTRL, 0x14u)) {
                return false;
        }

        /* Headphone-only path: the board is wired to HPL/HPR, and enabling the
         * speaker path has repeatedly destabilised bring-up on this hardware.
         */
        audio_debug_stage = 5;
        if (!codec_write_reg(1, AIC_HPDRIVER, 0x14u))
                return false;
        audio_debug_stage = 6;
        if (!codec_write_reg(1, AIC_DACMIXERROUTE, 0x44u))
                return false;
        audio_debug_stage = 7;
        if (!codec_write_reg(1, AIC_LANALOGHPL, 0x80u))
                return false;
        audio_debug_stage = 8;
        if (!codec_write_reg(1, AIC_RANALOGHPR, 0x80u))
                return false;
        audio_debug_stage = 9;
        if (!codec_write_reg(1, AIC_HPLGAIN, 0x36u))
                return false;
        audio_debug_stage = 10;
        if (!codec_write_reg(1, AIC_HPRGAIN, 0x36u))
                return false;
        audio_debug_stage = 12;
        audio_debug_raw("Audio codec dac power\n");
        if (!codec_write_reg(0, AIC_DACSETUP, 0xd4u) ||
            !codec_write_reg(0, AIC_DACMUTE, 0x00u) ||
            !codec_write_reg(0, AIC_LDACVOL, 0x00u) ||
            !codec_write_reg(0, AIC_RDACVOL, 0x00u) ||
#if defined(VINTAGE_NOTEBOOK_RP2350B)
            /* Notebook: no volume pot. VOL/MICDET is the headset mic / detect node HS_MIC (2.2 k to MICBIAS),
             * so D7 must stay 0 (DAC volume from registers 65/66, Table 7-141; pinmap.md section 6 row 6). */
            !codec_write_reg(0, AIC_VOLMICDET, 0x12u)) {
#else
            !codec_write_reg(0, AIC_VOLMICDET, 0x92u)) {
#endif
                return false;
        }
        audio_debug_stage = 13;
        if (!codec_write_reg(1, AIC_HPDRIVER, 0xd4u)) {
                return false;
        }
#if defined(VINTAGE_NOTEBOOK_RP2350B)
        /* Notebook: two speakers in parallel on SPKP / SPKM (J5 / J6). Mono class-D from the left mixer:
         * page 1 / reg 38 D7 = 1 route, D6-D0 = 6: -3 dB (Tables 7-154, 7-38); reg 42 = 0x04: 6 dB (the
         * lowest class-D gain), unmuted (Table 7-158); reg 32 D7 = 1 power up, D5-D1 reset value 00011
         * (Table 7-148). A plug in the headphone jack switches this stage off: codec_plug_watch().
         * Speaker cap: the two Same Sky CMS-181325 are
         * 8 ohm +/-15 %, so the pair is 3.4 ohm at worst, below the 4 ohm minimum across SPKP / SPKM
         * (SLAS667C 5.3). Full scale at 6 dB is 2.3 Vrms (SLAS667C 5.5, class-D SNR note), about 3.25 V peak at the 3.3 V SPKVDD rail: 0.96 A peak into 3.4 ohm against 0.81 A at
         * 4 ohm. 20 log10(3.4 / 4) = -1.41 dB, so the speaker path has to be at least 1.5 dB down (3 dB since 2026-12-23, see AIC_LANALOGSPL_CAPPED), which keeps the
         * peak current at or under the 4 ohm figure. Headphones are not affected. The class-D stage has
         * no current limit (an overcurrent latches it off): codec_speaker_watch() recovers it. */
        if (!codec_write_reg(1, AIC_LANALOGSPL, AIC_LANALOGSPL_CAPPED) ||
            !codec_write_reg(1, AIC_SPLGAIN, 0x04u) ||
            !codec_write_reg(1, AIC_SPKAMP, AIC_SPKAMP_ON)) {
                return false;
        }
        (void)codec_plug_detect_init();         /* headphones in the jack cut the speakers: codec_plug_watch() */
#endif
        audio_debug_stage = 14;
        audio_debug_raw("Audio codec done\n");
        return true;
}

#if defined(VINTAGE_NOTEBOOK_RP2350B)
/* Headphones cut the speakers, as a plug in a real PowerBook's jack does. The codec looks at the jack itself
 * (page 0 register 67, with MICBIAS on: the bring-up test read "plug without microphone" there, hptest.c): bits 6-5 are
 * 0 nothing, 1 a plug without microphone, 3 a headset with one. Asked four times a second from audio_task() on core 0,
 * where the speaker watch already talks to the codec; three equal answers in a row count. The headphone drivers stay on
 * all the time; only the class-D stage for the speakers is switched. */
#define AIC_MICBIAS                      46u    /* page 1 */
#define AIC_HEADSETDET                   67u    /* page 0 */
#define HP_WATCH_INTERVAL_US             250000
volatile uint32_t audio_hp_plug;                /* for the debugger: register 67 as last read, << 8 | 1 if the speakers are off */
/* for the debugger, once a second: [0] page 0 reg 37 (DAC flags, D4 = class-D stage powered) | page 1 reg 32 << 8 |
 * reg 42 << 16 | reg 38 << 24; [1] times switched off << 16 | times switched on; [2] page 1 reg 31 | page 0 reg 63 << 8 |
 * reg 64 << 16; [3] readings taken */
volatile uint32_t audio_spk_dbg[4];
/* A register port for the debugger: write 0x80000000 | 0x01000000 for a write | page << 16 | register << 8 | value; the
 * top bit goes away when it is done, and the low byte of audio_codec_port_result holds what was read (bit 8 = worked). */
volatile uint32_t audio_codec_port, audio_codec_port_result;
volatile uint32_t audio_dbg_tone;                /* debugger: 1 = play a steady test tone (audio_task) */
/* page 1 register 32 read back at start: after power-up | after the plug detection was switched on << 8 */
volatile uint32_t audio_spk_init_rb;
static bool spk_off_for_plug;

static bool codec_plug_detect_init(void)
{
        uint8_t a = 0xffu, b = 0xffu;
        bool ok;

        (void)codec_read_reg(1, AIC_SPKAMP, &a);
        ok = codec_write_reg(1, AIC_MICBIAS, 0x0au) && codec_write_reg(0, AIC_HEADSETDET, 0x80u);
        (void)codec_read_reg(1, AIC_SPKAMP, &b);
        audio_spk_init_rb = a | (uint32_t)b << 8;
        return ok;
}

/* The whole speaker path again, not only the power bit: route, gain and unmute, then power. */
static bool codec_speaker_on(void)
{
        return codec_write_reg(1, AIC_LANALOGSPL, AIC_LANALOGSPL_CAPPED) && codec_write_reg(1, AIC_SPLGAIN, 0x04u) &&
               codec_write_reg(1, AIC_SPKAMP, AIC_SPKAMP_ON);
}

static void codec_plug_watch(absolute_time_t now)
{
        static absolute_time_t last;
        static int prev = -1, same;
        static unsigned n;
        uint8_t r = 0, a = 0, b = 0, c = 0, d = 0;
        int plugged;

        if (codec_ready && (audio_codec_port & 0x80000000u) && !trackpad_bus_busy()) {
                uint32_t c = audio_codec_port;
                uint8_t v = (uint8_t)c;
                bool ok = (c & 0x01000000u) ? codec_write_reg((uint8_t)(c >> 16), (uint8_t)(c >> 8), v)
                                            : codec_read_reg((uint8_t)(c >> 16), (uint8_t)(c >> 8), &v);

                audio_codec_port_result = v | (ok ? 0x100u : 0u);
                audio_codec_port = c & 0x7fffffffu;
        }
        /* not in the first two seconds: the detection needs MICBIAS up and its own debounce before it is right */
        if (!codec_ready || absolute_time_diff_us(audio_ready_at, now) < 2000 * 1000 ||
            absolute_time_diff_us(last, now) < (int64_t)HP_WATCH_INTERVAL_US || trackpad_bus_busy())
                return;
        last = now;
        if (!codec_read_reg(0, AIC_HEADSETDET, &r))
                return;
        plugged = ((r >> 5) & 3u) != 0u;
        same = plugged == prev ? same + 1 : 0;
        prev = plugged;
        if (same >= 2 && (bool)plugged != spk_off_for_plug) {   /* three equal answers, 0.5 s */
                if (plugged ? codec_write_reg(1, AIC_SPKAMP, AIC_SPKAMP_OFF) : codec_speaker_on()) {
                        spk_off_for_plug = plugged;
                        audio_spk_dbg[1] += plugged ? 0x10000u : 1u;
                }
        }
        audio_hp_plug = (uint32_t)r << 8 | (spk_off_for_plug ? 1u : 0u);
        if ((++n & 3u) == 0u) {
                (void)codec_read_reg(0, AIC_DACFLAG1, &a);
                (void)codec_read_reg(1, AIC_SPKAMP, &b);
                (void)codec_read_reg(1, AIC_SPLGAIN, &c);
                (void)codec_read_reg(1, AIC_LANALOGSPL, &d);
                audio_spk_dbg[0] = a | (uint32_t)b << 8 | (uint32_t)c << 16 | (uint32_t)d << 24;
                (void)codec_read_reg(1, AIC_HPDRIVER, &a);
                (void)codec_read_reg(0, AIC_DACSETUP, &b);
                (void)codec_read_reg(0, AIC_DACMUTE, &c);
                audio_spk_dbg[2] = a | (uint32_t)b << 8 | (uint32_t)c << 16;
                audio_spk_dbg[3]++;
        }
}

/* Class-D overcurrent recovery (review C8). The speaker stage has no current limit: on an overcurrent it shuts
 * down and stays off until a speaker power-stage reset (reg 32 D7 0 -> 1) or a full codec reset (SLAS667C
 * 7.3.10.12.2). Checked four times a second from audio_task() on core 0, after the I2S DMA kick; i2c0 has no user on
 * another core by then (RTC, codec and trackpad, all core 0).
 * How a shutdown shows (found on the second board 2026-12-22): with
 * page 1 / reg 30 D1 at its reset value 0 the codec clears the power bit, reg 32 D7, by itself (Table 7-146), and the
 * short flag D0 is "valid only if class-D amplifier is powered up" (Table 7-148), so reg 32 then reads 0x06 with no
 * flag at all. The first version of this watch looked for D0 alone and never saw it: three of five hard starts ended
 * with the stage down for good. Now either sign counts: D0 set, or D7 gone while the speakers are wanted.
 * Not re-powered at once (an earlier build did, a quarter second after seeing it: on two of three hard starts the stage went
 * down again 0.7 s later, and within the next second the USB hub dropped off the bus in the middle of its
 * enumeration, which the USB host stack answers with a panic: the main core stopped, picture and pointer frozen).
 * A shutdown is logged, SPK_RETRY_US later the stage gets one power-stage reset; at most SPK_MAX_STAGE_RESETS in a
 * row (the datasheet advises against more than three: overheating into a real short), a reset that holds for
 * SPK_HOLD_US ends the row, and after a full row the stage is left down until the next start.
 * audio_spk_trip[] is for the debugger: [0] shutdowns seen, [1] ms since start of the first, [2] of the last,
 * [3] reg 32 as read at the last, [4] I2S buffers sent by then, [5] resets that held. */
#define SPK_RETRY_US                     (5 * 1000 * 1000)
#define SPK_HOLD_US                      (10 * 1000 * 1000)
volatile uint32_t audio_spk_trip[6];

static void codec_speaker_watch(absolute_time_t now)
{
        static absolute_time_t last_reset, down_since;
        static bool down;
        uint8_t amp = 0;

        if (!codec_ready || spk_left_off ||
            absolute_time_diff_us(spk_watch_last, now) < (int64_t)SPK_WATCH_INTERVAL_US ||
            trackpad_bus_busy())                /* 1.5 ms at most: next time round */
                return;
        spk_watch_last = now;
        if (!codec_read_reg(1, AIC_SPKAMP, &amp))
                return;
        if ((amp & 0x80u) && !(amp & AIC_SPKAMP_SHORT)) {
                down = false;
                if (spk_stage_resets && absolute_time_diff_us(last_reset, now) >= (int64_t)SPK_HOLD_US) {
                        spk_stage_resets = 0;
                        audio_spk_trip[5]++;
                }
                return;
        }
        if (!down) {
                down = true;
                down_since = now;
                audio_spk_trip[0]++;
                audio_spk_trip[2] = to_ms_since_boot(now);
                if (!audio_spk_trip[1])
                        audio_spk_trip[1] = audio_spk_trip[2];
                audio_spk_trip[3] = amp;
                audio_spk_trip[4] = audio_dma_irq_count;
                return;
        }
        if (absolute_time_diff_us(down_since, now) < (int64_t)SPK_RETRY_US)
                return;
        down = false;
        if (spk_stage_resets >= SPK_MAX_STAGE_RESETS) {
                (void)codec_write_reg(1, AIC_SPKAMP, AIC_SPKAMP_OFF);
                spk_left_off = true;
                return;
        }
        spk_stage_resets++;
        last_reset = now;
        if (codec_write_reg(1, AIC_SPKAMP, AIC_SPKAMP_OFF))
                (void)codec_speaker_on();
}
#endif

static void audio_codec_release(void)
{
        audio_debug_raw("Audio codec reset high\n");
        gpio_put(GPIO_I2S_RST, 1);
        busy_wait_ms(2);
}

static void audio_mclk_init(uint32_t target_hz)
{
        const uint32_t sys_hz = clock_get_hz(clk_sys);
        uint32_t best_wrap = 0;
        uint32_t best_div16 = 0;
        uint32_t best_actual = 0;
        uint64_t best_error = UINT64_MAX;
        const uint slice = pwm_gpio_to_slice_num(GPIO_I2S_MCLK);
        pwm_config config = pwm_get_default_config();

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

        if (!best_div16) {
                best_wrap = 15u;
                best_div16 = (uint32_t)((((uint64_t)sys_hz << 4) +
                                         (((uint64_t)target_hz * (best_wrap + 1u)) / 2u)) /
                                        ((uint64_t)target_hz * (best_wrap + 1u)));
                if (best_div16 < 16u)
                        best_div16 = 16u;
                best_actual = (uint32_t)((((uint64_t)sys_hz << 4) / best_div16) /
                                         (best_wrap + 1u));
        }

        gpio_set_function(GPIO_I2S_MCLK, GPIO_FUNC_PWM);
        pwm_config_set_wrap(&config, best_wrap);
        pwm_config_set_clkdiv_int_frac(&config, best_div16 >> 4, best_div16 & 0xf);
        pwm_init(slice, &config, false);
        pwm_set_gpio_level(GPIO_I2S_MCLK, (best_wrap + 1u) / 2u);
        pwm_set_enabled(slice, true);

        audio_mclk_actual_hz = best_actual;
}

static uint32_t audio_sample_rate_millihz(void)
{
        return (uint32_t)((((uint64_t)AUDIO_SAMPLE_RATE_NUM * 1000u) +
                           (AUDIO_SAMPLE_RATE_DEN / 2u)) /
                          AUDIO_SAMPLE_RATE_DEN);
}

static uint32_t audio_samples_for_ms(uint32_t duration_ms)
{
        return (uint32_t)((((uint64_t)AUDIO_SAMPLE_RATE_NUM * duration_ms) +
                           ((uint64_t)AUDIO_SAMPLE_RATE_DEN * 1000u / 2u)) /
                          ((uint64_t)AUDIO_SAMPLE_RATE_DEN * 1000u));
}

static uint32_t audio_phase_step_for_hz(uint32_t freq_hz)
{
        return (uint32_t)((((uint64_t)freq_hz << 32) * AUDIO_SAMPLE_RATE_DEN) /
                          AUDIO_SAMPLE_RATE_NUM);
}

static uint32_t audio_i2s_divider_fixed8(void)
{
        uint64_t denom = (uint64_t)AUDIO_SAMPLE_RATE_NUM * AUDIO_I2S_CYCLES_PER_FRAME;
        uint64_t numer = (uint64_t)clock_get_hz(clk_sys) * AUDIO_SAMPLE_RATE_DEN * 256u;
        uint32_t fixed8 = (uint32_t)((numer + (denom / 2u)) / denom);

        if (fixed8 < 256u)
                fixed8 = 256u;
        return fixed8;
}

/* BCLK and WCLK are the two side-set pins of i2s_audio.pio. The board decides
 * which of the two adjacent GPIOs carries which clock (see include/hw.h); the
 * PIO program with the matching side-set bit order is chosen here.
 */
#if GPIO_I2S_WCLK == GPIO_I2S_BCLK + 1
#define AUDIO_I2S_PROGRAM                i2s_audio_out_program
#define AUDIO_I2S_PROGRAM_GET_CONFIG     i2s_audio_out_program_get_default_config
#define AUDIO_I2S_CLOCK_BASE_PIN         GPIO_I2S_BCLK
#elif GPIO_I2S_BCLK == GPIO_I2S_WCLK + 1
#define AUDIO_I2S_PROGRAM                i2s_audio_out_wclk_first_program
#define AUDIO_I2S_PROGRAM_GET_CONFIG     i2s_audio_out_wclk_first_program_get_default_config
#define AUDIO_I2S_CLOCK_BASE_PIN         GPIO_I2S_WCLK
#else
#error "GPIO_I2S_BCLK and GPIO_I2S_WCLK must be adjacent GPIOs (side-set pins of i2s_audio.pio)"
#endif

static void audio_i2s_init(void)
{
        uint offset = pio_add_program(audio_pio, &AUDIO_I2S_PROGRAM);
        pio_sm_config config = AUDIO_I2S_PROGRAM_GET_CONFIG(offset);
        uint32_t fixed8 = audio_i2s_divider_fixed8();

        audio_pio_sm = pio_claim_unused_sm(audio_pio, true);

        sm_config_set_out_pins(&config, GPIO_I2S_DOUT, 1);
        pio_gpio_init(audio_pio, GPIO_I2S_DOUT);
        pio_sm_set_consecutive_pindirs(audio_pio, audio_pio_sm, GPIO_I2S_DOUT, 1, true);

        sm_config_set_sideset_pins(&config, AUDIO_I2S_CLOCK_BASE_PIN);
        pio_gpio_init(audio_pio, GPIO_I2S_BCLK);
        pio_gpio_init(audio_pio, GPIO_I2S_WCLK);
        pio_sm_set_consecutive_pindirs(audio_pio, audio_pio_sm, AUDIO_I2S_CLOCK_BASE_PIN, 2, true);

        sm_config_set_out_shift(&config, false, true, 32);
        sm_config_set_fifo_join(&config, PIO_FIFO_JOIN_TX);
        sm_config_set_clkdiv_int_frac8(&config, fixed8 >> 8, (uint8_t)fixed8);

        audio_i2s_clkdiv_fixed8 = fixed8;
        audio_i2s_target_millihz = audio_sample_rate_millihz();
        audio_i2s_actual_millihz =
                (uint32_t)((((uint64_t)clock_get_hz(clk_sys) * 256000u) +
                            ((uint64_t)fixed8 * AUDIO_I2S_CYCLES_PER_FRAME / 2u)) /
                           ((uint64_t)fixed8 * AUDIO_I2S_CYCLES_PER_FRAME));

        pio_sm_init(audio_pio, audio_pio_sm, offset, &config);
        pio_sm_set_enabled(audio_pio, audio_pio_sm, true);
}

static inline uint32_t audio_sample_to_slot(int16_t sample)
{
        /* The codec is in left-justified 32-bit mode, so 16-bit PCM must
         * be sign-extended and aligned to the top of the slot.
         */
        return ((uint32_t)(int32_t)sample) << 16;
}

static void __isr audio_dma_irq_handler(void)
{
        if (audio_dma_chan < 0)
                return;
        if (!(dma_hw->ints1 & (1u << audio_dma_chan)))
                return;

        dma_hw->ints1 = 1u << audio_dma_chan;
        audio_dma_irq_count++;

        audio_dma_active_buf ^= 1u;
        dma_channel_set_read_addr(audio_dma_chan, audio_dma_buf[audio_dma_active_buf], true);
        audio_fill_dma_buffer(audio_dma_active_buf ^ 1u);
}

static void audio_dma_init(void)
{
        dma_channel_config config;

        audio_dma_chan = dma_claim_unused_channel(true);
        config = dma_channel_get_default_config(audio_dma_chan);
        channel_config_set_transfer_data_size(&config, DMA_SIZE_32);
        channel_config_set_read_increment(&config, true);
        channel_config_set_write_increment(&config, false);
        channel_config_set_dreq(&config, pio_get_dreq(audio_pio, audio_pio_sm, true));

        dma_channel_configure(audio_dma_chan, &config,
                              &audio_pio->txf[audio_pio_sm],
                              audio_dma_buf[0],
                              AUDIO_DMA_WORDS,
                              false);

        dma_channel_set_irq1_enabled(audio_dma_chan, true);
        irq_set_exclusive_handler(DMA_IRQ_1, audio_dma_irq_handler);
        irq_set_enabled(DMA_IRQ_1, true);
}

static void audio_hw_init(void)
{
        gpio_init(GPIO_I2S_RST);
        gpio_set_dir(GPIO_I2S_RST, GPIO_OUT);
        gpio_put(GPIO_I2S_RST, 0);

        audio_mclk_init(AUDIO_TARGET_MCLK_HZ);

        gpio_init(GPIO_I2S_GPIO);
        gpio_set_dir(GPIO_I2S_GPIO, GPIO_IN);
#if defined(VINTAGE_NOTEBOOK_RP2350B)
        /* CODEC_INT: codec GPIO1 is high-impedance until codec_init sets it to INT1, and nothing else pulls the
         * net. On RP2350 A2 (erratum E9) the pad pull-down cannot hold an undriven input low; use the pull-up.
         * INT1 is active high, so ignore the pin until codec_ready. */
        gpio_pull_up(GPIO_I2S_GPIO);
#else
        gpio_pull_down(GPIO_I2S_GPIO);
#endif

        gpio_init(GPIO_I2S_DIN);
        gpio_set_dir(GPIO_I2S_DIN, GPIO_IN);
        gpio_disable_pulls(GPIO_I2S_DIN);

        i2c_deinit(AUDIO_I2C_PORT);
        gpio_init(PICO_DEFAULT_I2C_SDA_PIN);
        gpio_init(PICO_DEFAULT_I2C_SCL_PIN);
        gpio_set_function(PICO_DEFAULT_I2C_SDA_PIN, GPIO_FUNC_I2C);
        gpio_set_function(PICO_DEFAULT_I2C_SCL_PIN, GPIO_FUNC_I2C);
        gpio_pull_up(PICO_DEFAULT_I2C_SDA_PIN);
        gpio_pull_up(PICO_DEFAULT_I2C_SCL_PIN);
        i2c_init(AUDIO_I2C_PORT, AUDIO_I2C_BAUD_HZ);
}
