#include <stdbool.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/structs/sio.h"
#include "hardware/pwm.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"

#include "audio.h"
#include "alert_compat_data.h"
#include "hw.h"
#include "i2s_audio.pio.h"
#include "umac.h"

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
/* 8192 samples = 0.37 s at the Mac's 22.25 kHz . Playback keeps about two Mac frames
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

/* Diagnostic: when true, audio_task() bypasses the bridge entirely
 * and pushes a continuous 220 Hz square wave directly into the audio
 * ring. Used to isolate "is the speaker path clean?" from "is the
 * bridge producer smooth?". Verified clean on 2026-04-11 — leave
 * false in production.
 */
static const bool audio_force_test_tone = false;

/* Populated by external/umac/src/main.c when the guest invokes
 * A-trap 0xA9C9 (SysError). The heartbeat dumps these on a clean
 * line, since the interleaved A-trap firstime prints from core 1
 * routinely chop the inline log up.
 */
volatile uint32_t guest_last_syserror_code;
volatile uint32_t guest_last_syserror_pc;
volatile uint32_t guest_syserror_count;
volatile uint32_t guest_last_exception_vector;
volatile uint32_t guest_last_exception_pc;
volatile uint32_t guest_last_exception_opcode;
volatile uint32_t guest_last_exception_sr;
volatile uint32_t guest_last_exception_sp;
volatile uint32_t guest_exception_count;
volatile uint32_t guest_fatal_latched;
volatile uint32_t guest_fatal_vector;
volatile uint32_t guest_fatal_pc;
volatile uint32_t guest_fatal_opcode;
volatile uint32_t guest_fatal_sr;
volatile uint32_t guest_fatal_sp;
volatile uint32_t guest_fatal_trace_index;
volatile uint32_t guest_fatal_dar[16];
volatile uint32_t guest_fatal_trace_pc[32];
volatile uint16_t guest_fatal_trace_opcode[32];
volatile uint32_t guest_dbg_count;
volatile uint32_t guest_dbg_last_d0;
volatile uint32_t guest_dbg_last_a0;
volatile uint32_t guest_dbg_last_pc;

static const uint32_t mac_volume_mult[] = {
        8192u, 9362u, 10922u, 13107u, 16384u, 21845u, 32768u
};

static const uint8_t mac_volume_offset[] = {
        112u, 110u, 107u, 103u, 96u, 86u, 64u, 0u
};

static PIO audio_pio = pio1;
static uint audio_pio_sm;
static int audio_dma_chan = -1;
static uint8_t audio_dma_active_buf;
static uint32_t audio_dma_buf[2][AUDIO_DMA_WORDS];

static int16_t audio_ring[AUDIO_RING_SAMPLES];
static volatile uint32_t audio_ring_head;
static volatile uint32_t audio_ring_tail;
static int16_t mac_frame_samples[MAC_SOUND_FRAME_SAMPLES];
static bool audio_guest_frame_ready;
static uint32_t audio_guest_frame_pos;
static void audio_queue_compat_sound(const struct alert_compat_sound *sound,
                                     uint8_t volume);

bool audio_alert_start(uint16_t alert_id)
{
        const struct alert_compat_sound *sound = alert_compat_find(alert_id);
        uint8_t volume = 7u;

        if (!sound)
                return false;

        umac_get_sound_state(NULL, NULL, &volume);
        audio_alert_sound = sound;
        audio_alert_pos = 0;
        audio_guest_frame_ready = false;
        audio_guest_frame_pos = 0;
        audio_ring_head = 0;
        audio_ring_tail = 0;
        if (audio_ready) {
                audio_queue_compat_sound(sound, volume);
                audio_alert_sound = NULL;
                audio_alert_pos = 0;
        }
        return true;
}

static bool codec_write_reg(uint8_t page, uint8_t reg, uint8_t value);
static bool codec_read_reg(uint8_t page, uint8_t reg, uint8_t *value);

#if PICO_DEFAULT_UART == 0
#define AUDIO_DEBUG_UART uart0
#elif PICO_DEFAULT_UART == 1
#define AUDIO_DEBUG_UART uart1
#endif

static void audio_debug_raw(const char *message)
{
#ifdef AUDIO_DEBUG_UART
        if (uart_is_enabled(AUDIO_DEBUG_UART))
                uart_puts(AUDIO_DEBUG_UART, message);
#else
        (void)message;
#endif
}

uint8_t audio_debug_stage_get(void)
{
        return audio_debug_stage;
}

uint8_t audio_debug_i2c_op_get(void)
{
        return audio_i2c_trace_op;
}

uint8_t audio_debug_i2c_page_get(void)
{
        return audio_i2c_trace_page;
}

uint8_t audio_debug_i2c_reg_get(void)
{
        return audio_i2c_trace_reg;
}

int16_t audio_debug_i2c_rc_get(void)
{
        return audio_i2c_trace_rc;
}

uint32_t audio_debug_pcm_sig_get(void)
{
        return audio_last_pcm_sig;
}

uint32_t audio_debug_pcm_abs_get(void)
{
        return audio_last_pcm_abs;
}

int16_t audio_debug_pcm_min_get(void)
{
        return audio_last_pcm_min;
}

int16_t audio_debug_pcm_max_get(void)
{
        return audio_last_pcm_max;
}

uint32_t audio_debug_dma_sig_get(void)
{
        return audio_last_dma_sig;
}

uint32_t audio_debug_dma_abs_get(void)
{
        return audio_last_dma_abs;
}

int16_t audio_debug_dma_min_get(void)
{
        return audio_last_dma_min;
}

int16_t audio_debug_dma_max_get(void)
{
        return audio_last_dma_max;
}

static inline uint32_t audio_ring_level(void);

uint32_t audio_debug_underruns_get(void) { return audio_underruns; }
uint32_t audio_debug_dropped_get(void) { return audio_dropped_samples; }
uint32_t audio_debug_ring_level_get(void) { return audio_ring_level(); }
uint32_t audio_debug_irq_count_get(void) { return audio_dma_irq_count; }
uint32_t audio_debug_mclk_hz_get(void) { return audio_mclk_actual_hz; }
uint32_t audio_debug_i2s_target_millihz_get(void) { return audio_i2s_target_millihz; }
uint32_t audio_debug_i2s_actual_millihz_get(void) { return audio_i2s_actual_millihz; }
uint32_t audio_debug_i2s_clkdiv_fixed8_get(void) { return audio_i2s_clkdiv_fixed8; }

uint32_t audio_debug_dma_nonzero_get(void)
{
        return audio_last_dma_nonzero;
}

static void __attribute__((noreturn)) audio_fault_halt(uint32_t code, const char *name)
{
#if defined(__GNUC__) && defined(__arm__)
        register uint32_t lr_reg asm("lr");
#else
        uint32_t lr_reg = 0;
#endif
        audio_fault_code = code;
        audio_fault_lr = lr_reg;
        audio_debug_stage = (uint8_t)(0xe0u | (code & 0x0fu));
        audio_debug_raw("\nFAULT ");
        audio_debug_raw(name);
        audio_debug_raw(" core=");
        audio_debug_raw(sio_hw->cpuid ? "1" : "0");
        audio_debug_raw("\n");
        while (true)
                tight_loop_contents();
}

static void codec_log_status(const char *prefix)
{
        uint8_t dac_flag = 0;
        uint8_t irq44 = 0;
        uint8_t hp_drv = 0;
        uint8_t spk_amp = 0;

        if (!codec_read_reg(0, AIC_DACFLAG1, &dac_flag)) {
                printf("%s status read failed at %s page=%u reg=%u rc=%d\n",
                       prefix,
                       codec_error_step ? codec_error_step : "unknown",
                       codec_error_page,
                       codec_error_reg,
                       codec_error_rc);
                return;
        }

        (void)codec_read_reg(0, 44u, &irq44);
        (void)codec_read_reg(1, AIC_HPDRIVER, &hp_drv);
        (void)codec_read_reg(1, AIC_SPKAMP, &spk_amp);
        printf("%s DACFLAG1=0x%02x IRQ44=0x%02x HPDRV=0x%02x SPKAMP=0x%02x\n",
               prefix, dac_flag, irq44, hp_drv, spk_amp);
}

static void codec_capture_status(void)
{
        (void)codec_read_reg(0, AIC_DACFLAG1, (uint8_t *)&audio_status_dacflag1);
        (void)codec_read_reg(0, 44u, (uint8_t *)&audio_status_irq44);
        (void)codec_read_reg(1, AIC_HPDRIVER, (uint8_t *)&audio_status_hpdrv);
        (void)codec_read_reg(1, AIC_SPKAMP, (uint8_t *)&audio_status_spkamp);
}

static void codec_dump_regs_page0(const char *prefix)
{
        static const uint8_t regs[] = {
                AIC_CLKMUX, AIC_PLLPR, AIC_PLLJ, AIC_NDAC, AIC_MDAC,
                AIC_DOSRMSB, AIC_DOSRLSB, AIC_IFACE1, AIC_DACFLAG1, 44u,
                AIC_DACSETUP, AIC_DACMUTE, AIC_LDACVOL, AIC_RDACVOL
        };

        printf("%s p0", prefix);
        for (size_t i = 0; i < count_of(regs); i++) {
                uint8_t val = 0;
                if (!codec_read_reg(0, regs[i], &val))
                        printf(" %02x=??", regs[i]);
                else
                        printf(" %02x=%02x", regs[i], val);
        }
        printf("\n");
}

static void codec_dump_state(const char *prefix)
{
        codec_dump_regs_page0(prefix);
        codec_log_status(prefix);
}

static bool codec_hp_outputs_powered(void)
{
        uint8_t dac_flag = 0;

        if (!codec_read_reg(0, AIC_DACFLAG1, &dac_flag))
                return false;

        audio_hp_wait_last_dacflag = dac_flag;
        return (dac_flag & 0x22u) == 0x22u;
}

static void codec_wait_for_hp_power(uint32_t timeout_ms)
{
        uint32_t remaining_ms = timeout_ms;

        audio_debug_raw("Audio codec HP wait start\n");
        audio_hp_wait_loops = 0;
        audio_hp_wait_result = 0;

        while (remaining_ms) {
                audio_hp_wait_loops++;
                if (codec_hp_outputs_powered()) {
                        (void)codec_read_reg(0, 44u, (uint8_t *)&audio_hp_wait_last_irq44);
                        (void)codec_read_reg(1, AIC_HPDRIVER, (uint8_t *)&audio_hp_wait_last_hpdrv);
                        (void)codec_read_reg(1, AIC_SPKAMP, (uint8_t *)&audio_hp_wait_last_spkamp);
                        audio_hp_wait_result = 1;
                        audio_debug_raw("Audio codec HP wait ok\n");
                        printf("Audio codec HPL/HPR powered\n");
                        return;
                }
                busy_wait_ms(20);
                remaining_ms = remaining_ms > 20 ? remaining_ms - 20 : 0;
        }

        (void)codec_read_reg(0, 44u, (uint8_t *)&audio_hp_wait_last_irq44);
        (void)codec_read_reg(1, AIC_HPDRIVER, (uint8_t *)&audio_hp_wait_last_hpdrv);
        (void)codec_read_reg(1, AIC_SPKAMP, (uint8_t *)&audio_hp_wait_last_spkamp);
        audio_hp_wait_result = 2;
        audio_debug_raw("Audio codec HP wait timeout\n");
        codec_log_status("Audio codec HP wait timeout");
}

void __attribute__((noreturn)) HardFault_Handler(void)
{
        audio_fault_halt(1u, "HardFault");
}

void __attribute__((noreturn)) MemManage_Handler(void)
{
        audio_fault_halt(2u, "MemManage");
}

void __attribute__((noreturn)) BusFault_Handler(void)
{
        audio_fault_halt(3u, "BusFault");
}

void __attribute__((noreturn)) UsageFault_Handler(void)
{
        audio_fault_halt(4u, "UsageFault");
}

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
             * so D7 must stay 0 (DAC volume from registers 65/66, Table 7-141). */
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

/* Class-D overcurrent recovery. The speaker stage has no current limit: on an overcurrent it shuts
 * down and stays off until a speaker power-stage reset (reg 32 D7 0 -> 1) or a full codec reset (SLAS667C
 * 7.3.10.12.2). Checked four times a second from audio_task() on core 0, after the I2S DMA kick; i2c0 has no user on
 * another core by then (RTC, codec and trackpad, all core 0).
 * How a shutdown shows (found on the second board 2026-12-22): with
 * page 1 / reg 30 D1 at its reset value 0 the codec clears the power bit, reg 32 D7, by itself (Table 7-146), and the
 * short flag D0 is "valid only if class-D amplifier is powered up" (Table 7-148), so reg 32 then reads 0x06 with no
 * flag at all. The first version of this watch looked for D0 alone and never saw it: three of five hard starts ended
 * with the stage down for good. Now either sign counts: D0 set, or D7 gone while the speakers are wanted.
 * Not re-powered at once (pb12 did, a quarter second after seeing it: on two of three hard starts the stage went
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

static void codec_boot_beep(void)
{
        /* Disabled for now: the codec beep register sequence stalls this board
         * during init. Use the PCM/DMA tone path instead.
         */
}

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

static inline uint32_t audio_ring_level(void)
{
        return (audio_ring_head - audio_ring_tail) & AUDIO_RING_MASK;
}

static bool audio_ring_push(int16_t sample)
{
        uint32_t head = audio_ring_head;
        uint32_t next = (head + 1u) & AUDIO_RING_MASK;

        if (next == audio_ring_tail) {
                audio_dropped_samples++;
                return false;
        }

        audio_ring[head] = sample;
        audio_ring_head = next;
        return true;
}

static bool audio_ring_pop(int16_t *sample)
{
        uint32_t tail = audio_ring_tail;

        if (tail == audio_ring_head)
                return false;

        *sample = audio_ring[tail];
        audio_ring_tail = (tail + 1u) & AUDIO_RING_MASK;
        return true;
}

static void audio_queue_silence(uint32_t samples)
{
        for (uint32_t i = 0; i < samples; i++)
                audio_ring_push(0);
}

static void audio_queue_square_tone(uint32_t freq_hz, uint32_t duration_ms)
{
        uint32_t phase = 0;
        uint32_t samples = audio_samples_for_ms(duration_ms);
        const uint32_t step = audio_phase_step_for_hz(freq_hz);

        for (uint32_t i = 0; i < samples; i++) {
                uint32_t edge = i < AUDIO_TEST_RAMP_SAMPLES ? i :
                                (samples - 1u - i);
                int32_t sample = (phase & 0x80000000u) ?
                                 AUDIO_TEST_TONE_AMPLITUDE : -AUDIO_TEST_TONE_AMPLITUDE;

                if (edge < AUDIO_TEST_RAMP_SAMPLES)
                        sample = (sample * (int32_t)edge) / (int32_t)AUDIO_TEST_RAMP_SAMPLES;

                audio_ring_push((int16_t)sample);
                phase += step;
        }
}

static void __attribute__((unused)) audio_queue_doremi_test(void)	/* three notes, for a test by hand; not called */
{
        audio_queue_square_tone(AUDIO_TEST_DO_HZ, AUDIO_TEST_NOTE_MS);
        audio_queue_silence(audio_samples_for_ms(AUDIO_TEST_GAP_MS));
        audio_queue_square_tone(AUDIO_TEST_RE_HZ, AUDIO_TEST_NOTE_MS);
        audio_queue_silence(audio_samples_for_ms(AUDIO_TEST_GAP_MS));
        audio_queue_square_tone(AUDIO_TEST_MI_HZ, AUDIO_TEST_NOTE_MS);
}

static inline uint32_t audio_sample_to_slot(int16_t sample)
{
        /* The codec is in left-justified 32-bit mode, so 16-bit PCM must
         * be sign-extended and aligned to the top of the slot.
         */
        return ((uint32_t)(int32_t)sample) << 16;
}

/* An EQ for the built-in speakers (2026-12-25; the boot chime sounded higher than a
 * PowerBook's). Recorded with a microphone, the two small speakers give almost nothing below 400 Hz and are 10 to 15 dB too
 * strong from 1 to 5 kHz: of the chime's notes (261, 348, 522 Hz) only overtones were heard. Two filters in a row, each
 * y = (b0 x + b1 x1 + b2 x2 - a1 y1 - a2 y2) >> 13: a lift of 6 dB around 480 Hz and a shelf of -8 dB above 1.2 kHz.
 * Not with a plug in the jack. The result is held to 16 bits, so a full sound keeps the peak the speaker stage was sized
 * for. audio_eq_on and audio_eq_coef can be changed through the debug probe while a sound plays. */
volatile uint32_t audio_eq_on = 1;
volatile int32_t audio_eq_coef[2][5] = { { 8604, -15412, 6951, -15412, 7363 }, { 3691, -4965, 1760, -12839, 5132 } };
static int32_t audio_eq_state[2][4];            /* x1, x2, y1, y2 of each filter */

static int16_t __attribute__((noinline)) __not_in_flash_func(audio_eq_run)(int16_t sample)       /* one copy: three in line were 2.3 KB, and the Mac may grow by 0.8 KB before the PC's place in its disk moves */
{
        int32_t x = sample;

        if (!audio_eq_on || spk_off_for_plug)
                return sample;
        for (unsigned k = 0; k < 2u; k++) {
                const volatile int32_t *c = audio_eq_coef[k];
                int32_t *s = audio_eq_state[k];
                int64_t acc = (int64_t)c[0] * x + (int64_t)c[1] * s[0] + (int64_t)c[2] * s[1] -
                              (int64_t)c[3] * s[2] - (int64_t)c[4] * s[3];
                int32_t y = (int32_t)(acc >> 13);          /* a shift, not a division: the library's 64-bit divide costs 2 KB of flash the layout with the PC does not have */

                if (y > 262143) y = 262143;
                if (y < -262144) y = -262144;
                s[1] = s[0]; s[0] = x; s[3] = s[2]; s[2] = y;
                x = y;
        }
        return (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
}

static void audio_fill_dma_buffer(uint index)
{
        uint32_t sig = 2166136261u;
        uint32_t abs_sum = 0;
        int16_t sample_min = 32767;
        int16_t sample_max = -32768;
        uint32_t nonzero = 0;

        /* A cushion in the ring. The Mac's sound comes one tick (370 samples) at a time from the other
         * core, a few ms late whenever that core is busy (a card read, a heavy slice): with nothing held back the
         * output ran dry for a ms or two about once a second under Bad Apple at 512x384 (recorded: 107 flat spots
         * in 99 s). Nothing is taken out until AUDIO_RING_CUSHION samples are in, or a short sound has stopped
         * growing; an empty ring starts the wait again. Both rates come from the same clock, so the cushion stays. */
        static bool primed;
        static uint32_t waited, last_level;
        uint32_t level = audio_ring_level();

        if (!primed) {
                if (level >= AUDIO_RING_CUSHION) {
                        primed = true;
                } else if (level && level == last_level) {
                        if (++waited >= 4u)             /* about 46 ms without growth: the tail of a short sound */
                                primed = true;
                } else {
                        waited = 0;
                }
                last_level = level;
        }
        for (uint32_t frame = 0; frame < AUDIO_DMA_FRAMES; frame++) {
                int16_t sample = 0;

                if (primed && !audio_ring_pop(&sample)) {
                        audio_underruns++;
                        audio_ring_dry++;
                        primed = false;
                        waited = 0;
                }

                {
                        uint16_t us = (uint16_t)sample;
                        uint32_t mag = (sample < 0) ? (uint32_t)(-(int32_t)sample) :
                                                     (uint32_t)sample;

                        sig ^= (uint8_t)(us >> 8);
                        sig *= 16777619u;
                        sig ^= (uint8_t)us;
                        sig *= 16777619u;
                        abs_sum += mag;
                        if (sample < sample_min)
                                sample_min = sample;
                        if (sample > sample_max)
                                sample_max = sample;
                        if (sample)
                                nonzero++;
                }

                uint32_t slot = audio_sample_to_slot(audio_eq_run(sample));
                audio_dma_buf[index][frame * 2u] = slot;
                audio_dma_buf[index][frame * 2u + 1u] = slot;
        }

        if (nonzero) {
                audio_last_dma_sig = sig;
                audio_last_dma_abs = abs_sum;
                audio_last_dma_min = sample_min;
                audio_last_dma_max = sample_max;
                audio_last_dma_nonzero = nonzero;
                audio_dma_nonzero_fills++;
                if (sig != audio_dma_prev_active_sig) {
                        audio_dma_sig_changes++;
                        audio_dma_prev_active_sig = sig;
                }
        }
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
         * net. On RP2350 A2 (erratum E9) the pad pull-down cannot hold an undriven input low; use the pull-up
         * (seen on the first boards). INT1 is active high, so ignore the pin until codec_ready. */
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

static int16_t mac_u8_to_pcm(uint8_t sample, uint8_t volume)
{
        int32_t pcm = ((int32_t)sample - 128) << 8;

        pcm = (pcm * (int32_t)volume) / 7;
        if (pcm > 32767)
                pcm = 32767;
        if (pcm < -32768)
                pcm = -32768;
        return (int16_t)pcm;
}

static int16_t audio_guest_apply_gain(int16_t sample)
{
        int32_t boosted = (int32_t)sample * AUDIO_GUEST_PCM_GAIN;

        if (boosted > 32767)
                boosted = 32767;
        if (boosted < -32768)
                boosted = -32768;
        return (int16_t)boosted;
}

static uint8_t mac_apply_volume_u8(uint8_t sample, uint8_t volume);

static void audio_queue_compat_sound(const struct alert_compat_sound *sound,
                                     uint8_t volume)
{
        uint32_t pcm_sig = 2166136261u;
        uint32_t pcm_abs = 0;
        int16_t pcm_min = 32767;
        int16_t pcm_max = -32768;

        if (!sound)
                return;

        for (uint32_t i = 0; i < sound->sample_count; i++) {
                uint8_t raw = mac_apply_volume_u8(sound->samples[i], volume);
                int16_t sample = mac_u8_to_pcm(raw, 7u);
                uint16_t us;
                uint32_t mag;

                sample = audio_guest_apply_gain(sample);
                audio_ring_push(sample);

                us = (uint16_t)sample;
                mag = (sample < 0) ? (uint32_t)(-(int32_t)sample) :
                                     (uint32_t)sample;
                pcm_sig ^= (uint8_t)(us >> 8);
                pcm_sig *= 16777619u;
                pcm_sig ^= (uint8_t)us;
                pcm_sig *= 16777619u;
                pcm_abs += mag;
                if (sample < pcm_min)
                        pcm_min = sample;
                if (sample > pcm_max)
                        pcm_max = sample;
        }

        audio_last_pcm_sig = pcm_sig;
        audio_last_pcm_abs = pcm_abs;
        audio_last_pcm_min = pcm_min;
        audio_last_pcm_max = pcm_max;
}

static void audio_render_compat_frame(uint8_t volume)
{
        uint32_t pcm_sig = 2166136261u;
        uint32_t pcm_abs = 0;
        int16_t pcm_min = 32767;
        int16_t pcm_max = -32768;

        if (!audio_alert_sound) {
                memset(mac_frame_samples, 0, sizeof(mac_frame_samples));
                audio_guest_frame_ready = false;
                audio_guest_frame_pos = 0;
                audio_last_pcm_sig = pcm_sig;
                audio_last_pcm_abs = 0;
                audio_last_pcm_min = 0;
                audio_last_pcm_max = 0;
                return;
        }

        for (uint32_t i = 0; i < MAC_SOUND_FRAME_SAMPLES; i++) {
                uint8_t raw = 0x80u;
                int16_t sample;

                if (audio_alert_pos < audio_alert_sound->sample_count)
                        raw = audio_alert_sound->samples[audio_alert_pos++];

                raw = mac_apply_volume_u8(raw, volume);
                sample = mac_u8_to_pcm(raw, 7u);
                sample = audio_guest_apply_gain(sample);
                mac_frame_samples[i] = sample;

                {
                        uint16_t us = (uint16_t)sample;
                        uint32_t mag = (sample < 0) ? (uint32_t)(-(int32_t)sample) :
                                                     (uint32_t)sample;

                        pcm_sig ^= (uint8_t)(us >> 8);
                        pcm_sig *= 16777619u;
                        pcm_sig ^= (uint8_t)us;
                        pcm_sig *= 16777619u;
                        pcm_abs += mag;
                        if (sample < pcm_min)
                                pcm_min = sample;
                        if (sample > pcm_max)
                                pcm_max = sample;
                }
        }

        if (audio_alert_pos >= audio_alert_sound->sample_count)
                audio_alert_sound = NULL;

        audio_last_pcm_sig = pcm_sig;
        audio_last_pcm_abs = pcm_abs;
        audio_last_pcm_min = pcm_min;
        audio_last_pcm_max = pcm_max;
        audio_guest_frame_pos = 0;
        audio_guest_frame_ready = true;
}

static uint32_t audio_guest_t1_half_period_cycles(uint16_t t1_latch)
{
        uint32_t cycles = (uint32_t)t1_latch + 2u;

        return cycles ? cycles : 1u;
}

static void audio_guest_pb7_sync(bool timer_active, int pb7_square_wave,
                                 int pb7_level, uint16_t t1_latch)
{
        int mode = 0;

        if (timer_active)
                mode = pb7_square_wave ? 2 : 1;

        if (mode != audio_guest_pb7_last_mode ||
            t1_latch != audio_guest_pb7_last_latch) {
                audio_guest_pb7_last_mode = mode;
                audio_guest_pb7_last_latch = t1_latch;
                audio_guest_pb7_level = pb7_level ? 1 : 0;
                audio_guest_pb7_cycles_until_edge = audio_guest_t1_half_period_cycles(t1_latch);
                audio_guest_pb7_cycle_remainder = 0;
        }
}

/* Read the Mac low-memory global SoundBase ($266), which is the
 * authoritative pointer to the active sound buffer. The patched
 * 800x600 ROM does not actually swap between page2=0/1 buffers via
 * VIA RA bit 3 — that bit is left at 1 throughout, but the OS keeps
 * SoundBase pointing at the main buffer (0x3FFD00). If we follow the
 * page2 bit instead we end up reading the alt buffer offset
 * (0x3FA100), which on this build sits inside the framebuffer.
 * Always trust SoundBase; fall back to the standard main buffer if
 * it looks bogus.
 */
static unsigned int audio_guest_sound_buffer_offset(uint8_t *ram)
{
        uint32_t sb = ((uint32_t)ram[0x266] << 24) |
                      ((uint32_t)ram[0x267] << 16) |
                      ((uint32_t)ram[0x268] << 8) |
                      ((uint32_t)ram[0x269]);
        unsigned int max_offset = RAM_SIZE -
                                  (MAC_SOUND_FRAME_SAMPLES * MAC_SOUND_INTERLEAVE_BYTES);
        unsigned int main_off = umac_get_sound_buffer_offset(0);
        unsigned int alt_off = umac_get_sound_buffer_offset(1);

        sb &= 0x00ffffffu;
        if ((sb == main_off || sb == alt_off) && sb <= max_offset)
                return sb;
        if (sb >= (RAM_SIZE - 0x10000u) && sb <= max_offset)
                return sb;
        return main_off;
}

static int audio_guest_select_lane(uint8_t *ram, unsigned int base, bool *active_out,
                                   uint32_t *signature_out, uint32_t *even_sig_out,
                                   uint32_t *odd_sig_out, uint32_t *non_mid_out,
                                   uint32_t *absdev_out)
{
        uint32_t sig[2] = { 2166136261u, 2166136261u };
        uint32_t absdev[2] = { 0, 0 };
        uint32_t non_mid[2] = { 0, 0 };
        uint32_t transitions[2] = { 0, 0 };
        bool sig_changed[2];
        bool flat[2];
        uint8_t min_sample[2] = { 0xffu, 0xffu };
        uint8_t max_sample[2] = { 0x00u, 0x00u };
        uint8_t prev_sample[2] = { 0x80u, 0x80u };
        bool active[2];
        int lane = 0;

        for (uint32_t i = 0; i < MAC_SOUND_FRAME_SAMPLES; i++) {
                uint8_t even = ram[base + (i * MAC_SOUND_INTERLEAVE_BYTES)];
                uint8_t odd = ram[base + (i * MAC_SOUND_INTERLEAVE_BYTES) + 1u];

                sig[0] ^= even;
                sig[0] *= 16777619u;
                sig[1] ^= odd;
                sig[1] *= 16777619u;

                absdev[0] += even > 0x80u ? even - 0x80u : 0x80u - even;
                absdev[1] += odd > 0x80u ? odd - 0x80u : 0x80u - odd;
                if (even != 0x80u)
                        non_mid[0]++;
                if (odd != 0x80u)
                        non_mid[1]++;
                if (i) {
                        if (even != prev_sample[0])
                                transitions[0]++;
                        if (odd != prev_sample[1])
                                transitions[1]++;
                }
                if (even < min_sample[0])
                        min_sample[0] = even;
                if (even > max_sample[0])
                        max_sample[0] = even;
                if (odd < min_sample[1])
                        min_sample[1] = odd;
                if (odd > max_sample[1])
                        max_sample[1] = odd;
                prev_sample[0] = even;
                prev_sample[1] = odd;
        }

        flat[0] = transitions[0] < AUDIO_GUEST_ACTIVE_TRANSITIONS_MIN &&
                  (uint32_t)(max_sample[0] - min_sample[0]) <= 1u;
        flat[1] = transitions[1] < AUDIO_GUEST_ACTIVE_TRANSITIONS_MIN &&
                  (uint32_t)(max_sample[1] - min_sample[1]) <= 1u;
        active[0] = non_mid[0] >= AUDIO_GUEST_ACTIVE_NONMID_MIN &&
                    absdev[0] >= AUDIO_GUEST_ACTIVE_ABSDEV_MIN &&
                    !flat[0];
        active[1] = non_mid[1] >= AUDIO_GUEST_ACTIVE_NONMID_MIN &&
                    absdev[1] >= AUDIO_GUEST_ACTIVE_ABSDEV_MIN &&
                    !flat[1];
        sig_changed[0] = sig[0] != audio_guest_prev_even_sig;
        sig_changed[1] = sig[1] != audio_guest_prev_odd_sig;

        if (active[0] != active[1]) {
                lane = active[1] ? 1 : 0;
        } else if (active[0] && active[1] && flat[0] != flat[1]) {
                lane = flat[0] ? 1 : 0;
        } else if (active[0] && active[1] && sig_changed[0] != sig_changed[1]) {
                lane = sig_changed[1] ? 1 : 0;
        } else if (active[0] && active[1]) {
                lane = (transitions[1] > transitions[0]) ? 1 : 0;
                if (transitions[0] == transitions[1]) {
                        lane = (absdev[1] > absdev[0]) ? 1 : 0;
                        if (absdev[0] == absdev[1])
                                lane = (non_mid[1] > non_mid[0]) ? 1 : 0;
                }
                if (audio_guest_prev_lane >= 0) {
                        uint32_t prev_tr = transitions[audio_guest_prev_lane];
                        uint32_t other_tr = transitions[audio_guest_prev_lane ^ 1];
                        uint32_t prev_abs = absdev[audio_guest_prev_lane];
                        uint32_t other_abs = absdev[audio_guest_prev_lane ^ 1];

                        if (prev_tr + 4u >= other_tr &&
                            prev_abs + 128u >= other_abs)
                                lane = audio_guest_prev_lane;
                }
        } else if (audio_guest_prev_lane >= 0) {
                lane = audio_guest_prev_lane;
        }

        audio_guest_prev_even_sig = sig[0];
        audio_guest_prev_odd_sig = sig[1];
        audio_guest_byte_lane = (uint8_t)lane;
        if (active_out)
                *active_out = active[lane];
        if (signature_out)
                *signature_out = sig[lane];
        if (even_sig_out)
                *even_sig_out = sig[0];
        if (odd_sig_out)
                *odd_sig_out = sig[1];
        if (non_mid_out)
                *non_mid_out = non_mid[lane];
        if (absdev_out)
                *absdev_out = absdev[lane];
        return lane;
}

static uint8_t mac_apply_volume_u8(uint8_t sample, uint8_t volume)
{
        if (volume >= 7u)
                return sample;

        return (uint8_t)(((uint32_t)sample * mac_volume_mult[volume] >> 16) +
                         mac_volume_offset[volume]);
}

static uint8_t audio_guest_pb7_modulate_u8(uint8_t sample, bool timer_active,
                                           int pb7_square_wave, uint16_t t1_latch)
{
        uint64_t total;
        uint32_t cycles;
        uint32_t high_cycles = 0;
        uint32_t remaining;

        if (!timer_active)
                return sample;

        total = (uint64_t)audio_guest_pb7_cycle_remainder +
                ((uint64_t)AUDIO_VIA_TIMER_CLOCK_HZ * AUDIO_SAMPLE_RATE_DEN);
        cycles = (uint32_t)(total / AUDIO_SAMPLE_RATE_NUM);
        audio_guest_pb7_cycle_remainder = (uint32_t)(total % AUDIO_SAMPLE_RATE_NUM);

        if (!cycles)
                return audio_guest_pb7_level ? sample : 0u;

        remaining = cycles;
        while (remaining) {
                uint32_t run;

                if (!audio_guest_pb7_cycles_until_edge) {
                        if (audio_guest_pb7_level)
                                high_cycles += remaining;
                        break;
                }

                run = audio_guest_pb7_cycles_until_edge;
                if (run > remaining)
                        run = remaining;

                if (audio_guest_pb7_level)
                        high_cycles += run;

                remaining -= run;
                audio_guest_pb7_cycles_until_edge -= run;

                if (!audio_guest_pb7_cycles_until_edge) {
                        if (pb7_square_wave) {
                                audio_guest_pb7_level ^= 1;
                                audio_guest_pb7_cycles_until_edge =
                                        audio_guest_t1_half_period_cycles(t1_latch);
                        } else {
                                audio_guest_pb7_level = 1;
                                audio_guest_pb7_cycles_until_edge = 0;
                        }
                }
        }

        return (uint8_t)(((uint32_t)sample * high_cycles + (cycles / 2u)) / cycles);
}

/* Bridge self-test: cycle between 440 Hz and 1000 Hz sine waves,
 * switching every 3 seconds. Enabled by audio_bridge_test_tone.
 * This bypasses the guest entirely to prove the I2S path can
 * produce audibly distinct waveforms. Set to false for production. */
static bool audio_bridge_test_tone = false;
void audio_debug_set_test_tone(bool on) { audio_bridge_test_tone = on; }
static uint32_t audio_test_phase_accum = 0;
static uint32_t audio_test_frame_count = 0;

static void audio_render_mac_frame(int buffer_enabled, int page2, uint8_t volume, int lane,
                                   bool timer_active, int pb7_square_wave,
                                   int pb7_level, uint16_t t1_latch,
                                   bool buffer_changed_since_last_vbl)
{
        uint8_t *ram = ram_get_base();
        unsigned int base = audio_guest_sound_buffer_offset(ram);
        uint32_t pcm_sig = 2166136261u;
        uint32_t pcm_abs = 0;
        int16_t pcm_min = 32767;
        int16_t pcm_max = -32768;
        (void)page2;

        /* Bridge self-test: inject host-generated sine wave */
        if (audio_bridge_test_tone) {
                /* Switch frequency every 180 frames (~3 sec at 60 Hz) */
                uint32_t freq = (audio_test_frame_count / 180) & 1 ? 1000 : 440;
                /* Phase accumulator for continuous sine wave.
                 * phase_step = freq * 2^32 / sample_rate */
                uint32_t step = audio_phase_step_for_hz(freq);
                for (uint32_t i = 0; i < MAC_SOUND_FRAME_SAMPLES; i++) {
                        /* Fast sine approx: triangle wave from phase MSBs */
                        int32_t phase16 = (int32_t)(audio_test_phase_accum >> 16);
                        int16_t tri;
                        if (phase16 < 16384)
                                tri = (int16_t)(phase16 * 2);
                        else if (phase16 < 49152)
                                tri = (int16_t)(65536 - phase16 * 2);
                        else
                                tri = (int16_t)((phase16 - 65536) * 2);
                        /* Scale to ~75% max to avoid clipping */
                        int16_t sample = (int16_t)(tri * 3 / 4);
                        uint16_t us = (uint16_t)sample;
                        uint32_t mag = (sample < 0) ? (uint32_t)(-(int32_t)sample) :
                                                     (uint32_t)sample;

                        pcm_sig ^= (uint8_t)(us >> 8);
                        pcm_sig *= 16777619u;
                        pcm_sig ^= (uint8_t)us;
                        pcm_sig *= 16777619u;
                        pcm_abs += mag;
                        if (sample < pcm_min)
                                pcm_min = sample;
                        if (sample > pcm_max)
                                pcm_max = sample;
                        mac_frame_samples[i] = sample;
                        audio_test_phase_accum += step;
                }
                audio_last_pcm_sig = pcm_sig;
                audio_last_pcm_abs = pcm_abs;
                audio_last_pcm_min = pcm_min;
                audio_last_pcm_max = pcm_max;
                audio_guest_frame_pos = 0;
                audio_guest_frame_ready = true;
                audio_test_frame_count++;
                return;
        }

        if (audio_force_test_tone)
                volume = 7u;

        if (!volume) {
                audio_guest_pb7_last_mode = -1;
                audio_guest_pb7_cycle_remainder = 0;
                audio_guest_pb7_cycles_until_edge = 0;
                memset(mac_frame_samples, 0, sizeof(mac_frame_samples));
                audio_last_pcm_sig = pcm_sig;
                audio_last_pcm_abs = 0;
                audio_last_pcm_min = 0;
                audio_last_pcm_max = 0;
                audio_guest_frame_pos = 0;
                audio_guest_frame_ready = false;
                return;
        }

        audio_guest_pb7_sync(timer_active, pb7_square_wave, pb7_level, t1_latch);

        (void)buffer_changed_since_last_vbl;
        /* Previously we emitted silence here when the guest had not
         * touched SoundBase since the last host VBL — it eliminated the
         * 60 Hz VBL comb buzz at the cost of inserting 370 zero samples
         * per stale VBL. Those zero inserts create abrupt
         * signal→0→signal discontinuities that are audible as clicks /
         * micro-stutter when V_TICK is below 100%. Re-reading the stale
         * buffer (i.e. briefly repeating the last 370 samples) produces
         * a softer periodic artifact at the VBL rate that listeners
         * tend to find less objectionable than the clicks. */

        for (uint32_t i = 0; i < MAC_SOUND_FRAME_SAMPLES; i++) {
                uint8_t raw = buffer_enabled
                        ? ram[base + (i * MAC_SOUND_INTERLEAVE_BYTES) + (uint32_t)lane]
                        : 0x80u;
                int16_t sample;

                raw = audio_guest_pb7_modulate_u8(raw, timer_active, pb7_square_wave, t1_latch);
                raw = mac_apply_volume_u8(raw, volume);
                sample = mac_u8_to_pcm(raw, 7u);
                sample = audio_guest_apply_gain(sample);

                mac_frame_samples[i] = sample;
                {
                        uint16_t us = (uint16_t)sample;
                        uint32_t mag = (sample < 0) ? (uint32_t)(-(int32_t)sample) :
                                                     (uint32_t)sample;

                        pcm_sig ^= (uint8_t)(us >> 8);
                        pcm_sig *= 16777619u;
                        pcm_sig ^= (uint8_t)us;
                        pcm_sig *= 16777619u;
                        pcm_abs += mag;
                        if (sample < pcm_min)
                                pcm_min = sample;
                        if (sample > pcm_max)
                                pcm_max = sample;
                }
        }

        audio_last_pcm_sig = pcm_sig;
        audio_last_pcm_abs = pcm_abs;
        audio_last_pcm_min = pcm_min;
        audio_last_pcm_max = pcm_max;
        audio_guest_frame_pos = 0;
        audio_guest_frame_ready = true;
}

void audio_init(void)
{
        audio_debug_stage = 1;
        audio_fault_code = 0;
        audio_fault_lr = 0;
        audio_debug_raw("Audio hw init\n");
        audio_hw_init();

        audio_i2s_init();
        audio_dma_init();
        memset(audio_dma_buf, 0, sizeof(audio_dma_buf));
        audio_dma_active_buf = 0;
        audio_ring_head = 0;
        audio_ring_tail = 0;
        audio_dropped_samples = 0;
        audio_underruns = 0;
        audio_dma_irq_count = 0;
        audio_guest_enable_edges = 0;
        audio_guest_activation_edges = 0;
        audio_guest_deactivation_edges = 0;
        audio_fill_dma_buffer(0);
        audio_fill_dma_buffer(1);

        audio_debug_stage = 2;
        audio_debug_raw("Audio codec release\n");
        audio_codec_release();

        audio_debug_stage = 3;
        audio_debug_raw("Audio codec probe\n");
        audio_debug_raw("Audio codec init\n");
        if (!codec_probe()) {
                printf("Audio codec not found on I2C0\n");
                return;
        }

        codec_ready = codec_init();
        if (!codec_ready) {
                printf("Audio codec init failed at 0x%02x step=%s page=%u reg=%u rc=%d\n",
                       codec_addr,
                       codec_error_step ? codec_error_step : "unknown",
                       codec_error_page,
                       codec_error_reg,
                       codec_error_rc);
                return;
        }

        /* On this board the headphone-power status poll can wedge the
         * codec bring-up even after all required setup writes succeed.
         * Treat that status check as advisory and continue without a
         * blocking power-good poll so video/guest boot is not held
         * hostage by the audio control path.
         */
        audio_hp_wait_loops = 0;
        audio_hp_wait_result = 3;
        audio_debug_stage = 15;
        /* The codec is already configured at this point. On the target
         * board, spinning in busy_wait_ms() here can wedge core 1 and
         * prevent video/guest startup, so don't add an extra settle
         * delay on this path.
         */
        audio_debug_stage = 16;
        /* No tones of our own at the start: the first thing heard is the Macintosh's own chime, which its ROM plays through the emulated sound. */
        audio_debug_stage = 17;
        audio_fill_dma_buffer(0);
        audio_fill_dma_buffer(1);
        audio_debug_stage = 18;
        audio_ready = true;
        audio_guest_frame_ready = false;
        audio_guest_frame_pos = 0;
        audio_ready_at = get_absolute_time();
        audio_late_diag_pending = true;
        audio_startup_tone_pending = false;
        audio_debug_raw("Audio dma start\n");
        if (!audio_dma_started) {
                dma_channel_set_read_addr(audio_dma_chan, audio_dma_buf[0], true);
                audio_dma_started = true;
        }
        audio_debug_stage = 19;
        audio_debug_raw("Audio ready\n");
}

void audio_task(void)
{
        absolute_time_t now = get_absolute_time();

        if (audio_dma_started && audio_dma_chan >= 0 && !dma_channel_is_busy(audio_dma_chan))
                dma_channel_set_read_addr(audio_dma_chan, audio_dma_buf[audio_dma_active_buf], true);

#if defined(VINTAGE_NOTEBOOK_RP2350B)
        if (audio_ready) {
                codec_plug_watch(now);
                if (!spk_off_for_plug)          /* speakers switched off for a plug are not "recovered" */
                        codec_speaker_watch(now);
        }
#endif

#if defined(VINTAGE_NOTEBOOK_RP2350B)
        if (audio_dbg_tone && audio_ready) {
                /* 440 Hz square at a quarter of full scale for as long as the debugger holds audio_dbg_tone at 1:
                 * a sound that does not depend on the Mac, for telling a silent speaker path from a silent Mac */
                static uint32_t tphase;

                while (audio_ring_level() < AUDIO_RING_SAMPLES - 1024u) {
                        audio_ring_push((tphase < 25u) ? 8000 : -8000);
                        if (++tphase >= 50u)
                                tphase = 0;
                }
        }
#endif

        if (audio_force_test_tone && audio_ready) {
                /* Top the ring up with a continuous 220 Hz square
                 * wave. Bypasses the guest vsync producer entirely
                 * so we get a clean tone irrespective of umac
                 * scheduling jitter.
                 */
                static uint32_t phase;
                const uint32_t half = 50u;
                const int16_t hi = 16000;
                const int16_t lo = -16000;
                while (audio_ring_level() < AUDIO_RING_SAMPLES - 1024u) {
                        audio_ring_push((phase < half) ? hi : lo);
                        phase++;
                        if (phase >= 2u * half)
                                phase = 0;
                }
        }

        if (audio_ready && !audio_force_test_tone && audio_guest_frame_ready) {
                /* Drain this render's 370 samples into the ring exactly
                 * once. The previous version kept cycling back to idx=0
                 * when it exhausted the frame, spamming the ring with
                 * N copies of the same 16.6 ms chunk — audible as
                 * "dadadada" repeats whenever the ring dipped near
                 * LOW_WATER before the next render arrived. After the
                 * frame is consumed, clear frame_ready so the next
                 * audio_vsync() gets a fresh buffer before we push
                 * anything more. */
                while (audio_guest_frame_pos < MAC_SOUND_FRAME_SAMPLES) {
                        if (!audio_ring_push(mac_frame_samples[audio_guest_frame_pos]))
                                break;  /* ring full, try again later */
                        audio_guest_frame_pos++;
                }
                if (audio_guest_frame_pos >= MAC_SOUND_FRAME_SAMPLES)
                        audio_guest_frame_ready = false;
        }

        if (audio_runtime_diag && audio_ready && audio_late_diag_pending &&
            absolute_time_diff_us(audio_ready_at, now) >= 1500 * 1000) {
                audio_late_diag_pending = false;
                codec_capture_status();
                printf("Audio late status DACFLAG1=0x%02x IRQ44=0x%02x HPDRV=0x%02x SPKAMP=0x%02x\n",
                       audio_status_dacflag1,
                       audio_status_irq44,
                       audio_status_hpdrv,
                       audio_status_spkamp);
                audio_debug_raw("Audio late status captured\n");
        }

        if (audio_runtime_diag &&
            absolute_time_diff_us(audio_last_log, now) >= 5 * 1000 * 1000) {
                audio_last_log = now;
                if (audio_dropped_samples || audio_underruns) {
                        printf("Audio stats: irq=%" PRIu32 " ring=%" PRIu32 " underruns=%" PRIu32
                               " dropped=%" PRIu32 " codec=%s mclk=%" PRIu32 "\n",
                               audio_dma_irq_count,
                               audio_ring_level(),
                               audio_underruns,
                               audio_dropped_samples,
                               codec_ready ? "ok" : "missing",
                               audio_mclk_actual_hz);
                        audio_dropped_samples = 0;
                        audio_underruns = 0;
                }
        }
}

void audio_vsync(uint32_t frame_us)
{
        int enabled = 0;
        int effective_enabled;
        int page2 = 0;
        int lane;
        int gate_enabled = 0;
        int pb7_timer_output_enabled = 0;
        int pb7_square_wave = 0;
        int pb7_level = 1;
        int t1_running = 0;
        uint8_t via_acr = 0;
        uint8_t via_ddrb = 0;
        uint8_t via_rb = 0;
        uint8_t via_ier = 0;
        uint8_t via_ifr = 0;
        uint32_t via_pb7_edges = 0;
        int via_pb7_level_sampled = 1;
        uint32_t timer_write_count;
        uint32_t timer_read_count;
        uint32_t t1_service_count;
        uint8_t volume = 0;
        uint16_t t1_latch = 0xffffu;
        uint32_t buffer_sig = 0;
        uint32_t even_sig = 0;
        uint32_t odd_sig = 0;
        uint32_t non_mid = 0;
        uint32_t absdev = 0;
        bool buffer_active;
        bool buffer_changed;
        bool timer_sound_active;
        bool buffer_sound_active;
        bool timer_service_pulse;
        bool sound_now_active;

        if (!audio_ready)
                return;

        (void)frame_us;

#ifdef UMAC_PB100
        /* The PowerBook 100 has a sound chip of its own (umac pb100.c): it hands over one screen tick of sound, 370 samples
         * at the same 22.257 kHz as the Plus's sound buffer, already at the Mac's volume. None of the Plus's sound buffer,
         * PB7 gate or alert stand-ins below apply to it. */
        {
                extern int pb100_sound_frame(int16_t *out, unsigned n);

                if (pb100_sound_frame(mac_frame_samples, MAC_SOUND_FRAME_SAMPLES)) {
                        audio_guest_frame_pos = 0;
                        audio_guest_frame_ready = true;
                } else {
                        audio_guest_frame_ready = false;
                        audio_guest_frame_pos = 0;
                }
                return;
        }
#endif

        if (audio_alert_sound) {
                umac_get_sound_state(NULL, NULL, &volume);
                audio_render_compat_frame(volume);
                return;
        }

        umac_get_sound_state(NULL, &page2, &volume);
        via_get_sound_output_state(&pb7_timer_output_enabled, &pb7_square_wave,
                                   &pb7_level, &t1_running, &t1_latch);
        via_get_debug_state(&via_acr, &via_ddrb, &via_rb, &via_ier, &via_ifr);
        via_get_pb7_activity(&via_pb7_edges, &via_pb7_level_sampled);
        timer_write_count = via_debug_timer_write_count();
        timer_read_count = via_debug_timer_read_count();
        t1_service_count = via_debug_t1_service_count();
        /* Test-tone is now injected directly into the audio ring from
         * audio_task() so it bypasses the vsync-rate producer entirely.
         * See audio_task for the actual generator.
         */
        lane = audio_guest_select_lane(ram_get_base(),
                                       audio_guest_sound_buffer_offset(ram_get_base()),
                                       &buffer_active, &buffer_sig, &even_sig, &odd_sig,
                                       &non_mid, &absdev);
        gate_enabled = ((via_ddrb & 0x80u) != 0u) && ((via_rb & 0x80u) == 0u);
        if (audio_force_test_tone)
                gate_enabled = 1;
        enabled = gate_enabled;
        timer_sound_active = pb7_timer_output_enabled && t1_running;
        timer_service_pulse = gate_enabled &&
                              (t1_service_count != audio_last_guest_t1_services);
        audio_last_guest_timer_writes = timer_write_count;
        audio_last_guest_timer_reads = timer_read_count;
        audio_last_guest_t1_services = t1_service_count;
        buffer_changed = (page2 != audio_guest_prev_page2) ||
                         (lane != audio_guest_prev_lane) ||
                         (buffer_sig != audio_guest_prev_sig);
        audio_guest_prev_page2 = page2;
        audio_guest_prev_lane = lane;
        audio_guest_prev_sig = buffer_sig;
        /* Compact Mac sampled sound is gated by PB7. Buffer activity alone
         * is not enough to make sound, but it is still useful to detect
         * whether the guest has valid sample data loaded for the current page.
         */
        buffer_sound_active = buffer_active && gate_enabled;
        sound_now_active = buffer_sound_active || timer_sound_active;
        if (sound_now_active) {
                audio_guest_running = true;
                audio_guest_silence_vbls = 0;
                audio_guest_stale_vbls = 0;
                audio_guest_timer_vbls = (timer_sound_active || timer_service_pulse) ?
                                         AUDIO_GUEST_TIMER_ONLY_HOLD_VBLS : 0;
        } else if (audio_guest_running) {
                if (timer_service_pulse) {
                        audio_guest_timer_vbls = AUDIO_GUEST_TIMER_ONLY_HOLD_VBLS;
                        audio_guest_silence_vbls = 0;
                        audio_guest_stale_vbls = 0;
                } else if (audio_guest_timer_vbls) {
                        audio_guest_timer_vbls--;
                        audio_guest_silence_vbls = 0;
                        audio_guest_stale_vbls = 0;
                } else if (!buffer_active) {
                        audio_guest_stale_vbls = 0;
                        if (audio_guest_silence_vbls < AUDIO_GUEST_SILENCE_STOP_VBLS) {
                                audio_guest_silence_vbls++;
                        } else {
                                audio_guest_running = false;
                        }
                } else if (buffer_changed) {
                        audio_guest_silence_vbls = 0;
                        audio_guest_stale_vbls = 0;
                } else if (audio_guest_stale_vbls < AUDIO_GUEST_STALE_STOP_VBLS) {
                        audio_guest_silence_vbls = 0;
                        audio_guest_stale_vbls++;
                } else {
                        audio_guest_silence_vbls = 0;
                        audio_guest_stale_vbls = 0;
                        audio_guest_running = false;
                }
        } else {
                audio_guest_silence_vbls = 0;
                audio_guest_stale_vbls = 0;
                audio_guest_timer_vbls = 0;
        }

        effective_enabled = audio_guest_running && volume != 0;
        if (!effective_enabled) {
                audio_guest_frame_ready = false;
                audio_guest_frame_pos = 0;
        }
        if (enabled && audio_last_guest_enabled == 0)
                audio_guest_enable_edges++;
        if (effective_enabled && audio_last_guest_effective == 0)
                audio_guest_activation_edges++;
        if (!effective_enabled && audio_last_guest_effective == 1)
                audio_guest_deactivation_edges++;

        if (enabled != audio_last_guest_enabled ||
            page2 != audio_last_guest_page2 ||
            volume != audio_last_guest_volume ||
            lane != audio_last_guest_lane ||
            effective_enabled != audio_last_guest_effective ||
            (int)audio_guest_running != audio_last_guest_running ||
            (int)buffer_changed != audio_last_guest_changed ||
            (int)non_mid != audio_last_guest_non_mid ||
            (int)absdev != audio_last_guest_absdev ||
            pb7_timer_output_enabled != audio_last_guest_pb7_timer ||
            pb7_square_wave != audio_last_guest_pb7_square ||
            via_acr != audio_last_guest_acr ||
            via_ddrb != audio_last_guest_ddrb ||
            via_rb != audio_last_guest_rb ||
            via_ier != audio_last_guest_ier ||
            via_ifr != audio_last_guest_ifr ||
            via_pb7_edges != audio_last_guest_pb7_edges ||
            via_pb7_level_sampled != audio_last_guest_pb7_level_sampled ||
            (int)buffer_active != audio_last_guest_buffer_active ||
            t1_latch != audio_last_guest_t1_latch ||
            buffer_sig != audio_last_guest_buffer_sig ||
            even_sig != audio_last_guest_even_sig ||
            odd_sig != audio_last_guest_odd_sig) {
                bool should_log = audio_runtime_diag &&
                                  (audio_guest_trace ||
                                  enabled != audio_last_guest_enabled ||
                                  effective_enabled != audio_last_guest_effective ||
                                  volume != audio_last_guest_volume ||
                                  page2 != audio_last_guest_page2 ||
                                  buffer_changed);
                audio_last_guest_enabled = enabled;
                audio_last_guest_page2 = page2;
                audio_last_guest_volume = volume;
                audio_last_guest_lane = lane;
                audio_last_guest_effective = effective_enabled;
                audio_last_guest_running = audio_guest_running ? 1 : 0;
                audio_last_guest_changed = buffer_changed ? 1 : 0;
                audio_last_guest_non_mid = (int)non_mid;
                audio_last_guest_absdev = (int)absdev;
                audio_last_guest_pb7_timer = pb7_timer_output_enabled;
                audio_last_guest_pb7_square = pb7_square_wave;
                audio_last_guest_acr = via_acr;
                audio_last_guest_ddrb = via_ddrb;
                audio_last_guest_rb = via_rb;
                audio_last_guest_ier = via_ier;
                audio_last_guest_ifr = via_ifr;
                audio_last_guest_pb7_edges = via_pb7_edges;
                audio_last_guest_pb7_level_sampled = via_pb7_level_sampled;
                audio_last_guest_buffer_active = buffer_active;
                audio_last_guest_buffer_sig = buffer_sig;
                audio_last_guest_even_sig = even_sig;
                audio_last_guest_odd_sig = odd_sig;
                audio_last_guest_t1_latch = t1_latch;
                if (should_log) {
                        uint32_t pcm_sig = audio_debug_pcm_sig_get();
                        uint32_t pcm_abs = audio_debug_pcm_abs_get();
                        int16_t pcm_min = audio_debug_pcm_min_get();
                        int16_t pcm_max = audio_debug_pcm_max_get();
                        uint32_t dma_sig = audio_last_dma_sig;
                        uint32_t dma_abs = audio_last_dma_abs;
                        int16_t dma_min = audio_last_dma_min;
                        int16_t dma_max = audio_last_dma_max;
                        uint32_t dma_nonzero = audio_last_dma_nonzero;

                        printf("Guest sound enabled=%d effective=%d running=%d silent=%" PRIu32
                               " stale=%" PRIu32 " changed=%d page2=%d volume=%u active=%d nonmid=%" PRIu32
                               " absdev=%" PRIu32 " lane=%d sig=%08" PRIx32
                               " pb7=%d sq=%d lvl=%d t1=%04x acr=%02x ddrb=%02x rb=%02x ier=%02x ifr=%02x edges=%" PRIu32 " pb7out=%d"
                               " even=%08" PRIx32 " odd=%08" PRIx32
                               " pcm=%08" PRIx32 " pabs=%" PRIu32 " pmin=%d pmax=%d"
                               " dma=%08" PRIx32 " dabs=%" PRIu32 " dmin=%d dmax=%d dnon=%" PRIu32 "\n",
                               enabled, effective_enabled, audio_guest_running ? 1 : 0,
                               audio_guest_silence_vbls, audio_guest_stale_vbls,
                               buffer_changed ? 1 : 0, page2,
                               (unsigned int)volume, buffer_active ? 1 : 0, non_mid, absdev, lane,
                               buffer_sig,
                               pb7_timer_output_enabled ? 1 : 0,
                               pb7_square_wave ? 1 : 0,
                               pb7_level ? 1 : 0,
                               (unsigned int)t1_latch,
                               (unsigned int)via_acr,
                               (unsigned int)via_ddrb,
                               (unsigned int)via_rb,
                               (unsigned int)via_ier,
                               (unsigned int)via_ifr,
                               via_pb7_edges,
                               via_pb7_level_sampled,
                               even_sig, odd_sig,
                               pcm_sig, pcm_abs, pcm_min, pcm_max,
                               dma_sig, dma_abs, dma_min, dma_max, dma_nonzero);
                }
        }

        if (audio_runtime_diag &&
            (audio_guest_enable_edges || audio_guest_activation_edges || audio_guest_deactivation_edges)) {
                static uint32_t last_logged_enable_edges;
                static uint32_t last_logged_activation_edges;
                static uint32_t last_logged_deactivation_edges;

                if (audio_guest_enable_edges != last_logged_enable_edges ||
                    audio_guest_activation_edges != last_logged_activation_edges ||
                    audio_guest_deactivation_edges != last_logged_deactivation_edges) {
                        last_logged_enable_edges = audio_guest_enable_edges;
                        last_logged_activation_edges = audio_guest_activation_edges;
                        last_logged_deactivation_edges = audio_guest_deactivation_edges;
                        printf("Guest sound edges: enable=%" PRIu32 " on=%" PRIu32 " off=%" PRIu32 "\n",
                               audio_guest_enable_edges,
                               audio_guest_activation_edges,
                               audio_guest_deactivation_edges);
                }
        }
        {
                static uint32_t hb_count;
                if (audio_runtime_diag && ++hb_count >= 300u) {
                        /* Absolute wall-clock timestamp for the whole
                         * HB block. All HB_* lines below print this
                         * same `t=` prefix so the log parser / human
                         * reader can see the real interval between
                         * heartbeats independently of whatever guest
                         * ticks show. */
                        uint64_t hb_t_us = time_us_64();
                        static uint64_t hb_prev_t_us;
                        uint64_t hb_gap_us = hb_t_us - hb_prev_t_us;
                        hb_prev_t_us = hb_t_us;
                        printf("HB t=%llu gap_us=%llu\n",
                               (unsigned long long)hb_t_us,
                               (unsigned long long)hb_gap_us);
                        uint8_t *r = ram_get_base();
                        uint32_t soundbase = ((uint32_t)r[0x266] << 24) |
                                             ((uint32_t)r[0x267] << 16) |
                                             ((uint32_t)r[0x268] << 8) |
                                             ((uint32_t)r[0x269]);
                        /* CurApName is at $910, Pascal string max 32. */
                        char curap[33] = {0};
                        unsigned int alen = r[0x910];
                        if (alen > 31u) alen = 31u;
                        for (unsigned int i = 0; i < alen; i++) {
                                uint8_t c = r[0x911 + i];
                                curap[i] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
                        }
                        curap[alen] = 0;
                        {
                                static char prev_curap[33];
                                if (strcmp(prev_curap, curap) != 0) {
                                        printf("CURAP CHANGE: \"%s\" -> \"%s\"\n",
                                               prev_curap, curap);
                                        strncpy(prev_curap, curap, sizeof(prev_curap) - 1);
                                }
                        }
                        printf("HB curap=\"%s\" syserr count=%" PRIu32
                               " last_code=%" PRIu32 " (0x%" PRIx32 ") last_pc=%08" PRIx32 "\n",
                               curap, guest_syserror_count,
                               guest_last_syserror_code,
                               guest_last_syserror_code,
                               guest_last_syserror_pc);
                        printf("HB exc count=%" PRIu32 " last_vec=%" PRIu32
                               " last_pc=%08" PRIx32 " last_op=%04" PRIx32
                               " sr=%04" PRIx32 " sp=%08" PRIx32 "\n",
                               guest_exception_count,
                               guest_last_exception_vector,
                               guest_last_exception_pc,
                               guest_last_exception_opcode & 0xffffu,
                               guest_last_exception_sr & 0xffffu,
                               guest_last_exception_sp);
                        printf("HB fatal latched=%" PRIu32 " vec=%" PRIu32
                               " pc=%08" PRIx32 " op=%04" PRIx32
                               " sr=%04" PRIx32 " sp=%08" PRIx32 "\n",
                               guest_fatal_latched,
                               guest_fatal_vector,
                               guest_fatal_pc,
                               guest_fatal_opcode & 0xffffu,
                               guest_fatal_sr & 0xffffu,
                               guest_fatal_sp);
                        unsigned int main_off = umac_get_sound_buffer_offset(0);
                        unsigned int alt_off = umac_get_sound_buffer_offset(1);
                        /* Many old Mac Plus apps hardcode the 1 MB-layout
                         * sound buffer at 0xFFD00 / 0xFA100 regardless of
                         * installed RAM. Probe those too. */
                        uint32_t legacy_main = ((uint32_t)r[0xffd00] << 24) |
                                               ((uint32_t)r[0xffd02] << 16) |
                                               ((uint32_t)r[0xffd04] << 8) |
                                               ((uint32_t)r[0xffd06]);
                        uint32_t legacy_alt = ((uint32_t)r[0xfa100] << 24) |
                                              ((uint32_t)r[0xfa102] << 16) |
                                              ((uint32_t)r[0xfa104] << 8) |
                                              ((uint32_t)r[0xfa106]);
                        printf("HB legacy1M main[ffd00]=%08" PRIx32
                               " alt[fa100]=%08" PRIx32 "\n",
                               legacy_main, legacy_alt);
                        printf("HB dbg count=%" PRIu32 " d0=%08" PRIx32
                               " a0=%08" PRIx32 " pc=%08" PRIx32 "\n",
                               guest_dbg_count, guest_dbg_last_d0,
                               guest_dbg_last_a0, guest_dbg_last_pc);
                        /* Breadcrumb counter removed — writing to fixed
                         * addresses in the 68K vector table ($100, $110)
                         * corrupted MultiFinder's TRAP dispatch. The
                         * SysBeep Test app now uses only stack-allocated
                         * data. E2E assertion A6 is removed. */
                        /* Mac OS TickCount lives at $16A (long, 60 Hz).
                         * Tracking delta between heartbeats gives us
                         * the effective guest tick rate. */
                        uint32_t guest_ticks =
                                ((uint32_t)r[0x16a] << 24) |
                                ((uint32_t)r[0x16b] << 16) |
                                ((uint32_t)r[0x16c] << 8) |
                                ((uint32_t)r[0x16d]);
                        static uint32_t prev_guest_ticks;
                        static uint64_t prev_wall_us;
                        uint64_t now_us = time_us_64();
                        uint64_t wall_dt = now_us - prev_wall_us;
                        uint32_t tick_dt = guest_ticks - prev_guest_ticks;
                        /* Expected: 60 ticks per real second. */
                        uint32_t expected = (uint32_t)((wall_dt * 60ull) /
                                                       1000000ull);
                        printf("HB ticks=%" PRIu32 " delta=%" PRIu32
                               " wall_dt_us=%llu expected=%" PRIu32
                               " ratio=%u%%\n",
                               guest_ticks, tick_dt,
                               (unsigned long long)wall_dt, expected,
                               expected ? (unsigned)((tick_dt * 100u) / expected) : 0u);
                        prev_guest_ticks = guest_ticks;
                        prev_wall_us = now_us;
                        uint32_t main_first =
                                ((uint32_t)r[main_off] << 24) |
                                ((uint32_t)r[main_off + 2] << 16) |
                                ((uint32_t)r[main_off + 4] << 8) |
                                ((uint32_t)r[main_off + 6]);
                        uint32_t alt_first =
                                ((uint32_t)r[alt_off] << 24) |
                                ((uint32_t)r[alt_off + 2] << 16) |
                                ((uint32_t)r[alt_off + 4] << 8) |
                                ((uint32_t)r[alt_off + 6]);
                        hb_count = 0;
                        uint32_t pcm_sig = audio_debug_pcm_sig_get();
                        uint32_t pcm_abs = audio_debug_pcm_abs_get();
                        int16_t pcm_min = audio_debug_pcm_min_get();
                        int16_t pcm_max = audio_debug_pcm_max_get();
                        uint32_t dma_sig = audio_last_dma_sig;
                        uint32_t dma_abs = audio_last_dma_abs;
                        int16_t dma_min = audio_last_dma_min;
                        int16_t dma_max = audio_last_dma_max;
                        uint32_t dma_nonzero = audio_last_dma_nonzero;
                        printf("HB sound p2=%d vol=%u gate=%d act=%d chg=%d nm=%" PRIu32
                               " absd=%" PRIu32 " sig=%08" PRIx32 " sb=%08" PRIx32
                               " lane=%d eff=%d even=%08" PRIx32 " odd=%08" PRIx32
                               " pcm=%08" PRIx32 " pabs=%" PRIu32 " pmin=%d pmax=%d"
                               " dma=%08" PRIx32 " dabs=%" PRIu32 " dmin=%d dmax=%d dnon=%" PRIu32
                               " mO=%06x m4=%08" PRIx32 " aO=%06x a4=%08" PRIx32
                               " dfill=%" PRIu32 " dchg=%" PRIu32
                               " pb7o=%d t1r=%d sq=%d run=%d\n",
                               page2, (unsigned)volume, gate_enabled,
                               buffer_active ? 1 : 0, buffer_changed ? 1 : 0,
                               non_mid, absdev, buffer_sig, soundbase,
                               lane, effective_enabled, even_sig, odd_sig,
                               pcm_sig, pcm_abs, pcm_min, pcm_max,
                               dma_sig, dma_abs, dma_min, dma_max, dma_nonzero,
                               main_off, main_first, alt_off, alt_first,
                               audio_dma_nonzero_fills, audio_dma_sig_changes,
                               pb7_timer_output_enabled ? 1 : 0,
                               t1_running, pb7_square_wave,
                               audio_guest_running ? 1 : 0);
                }
        }
        audio_render_mac_frame(effective_enabled, page2, volume, lane,
                               timer_sound_active, pb7_square_wave,
                               pb7_level, t1_latch,
                               buffer_changed);
}
