#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/sync.h"
#include "hardware/vreg.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "pico/time.h"

#include "hw.h"
#include "rp2_psram.h"

#ifndef PICO_PSRAM_PROBE_BYTES
#define PICO_PSRAM_PROBE_BYTES (4u * 1024u * 1024u)
#endif

#ifndef PICO_PSRAM_PROBE_QUICK_MS
#define PICO_PSRAM_PROBE_QUICK_MS 2000u
#endif

#ifndef PICO_PSRAM_PROBE_CONFIRM_MS
#define PICO_PSRAM_PROBE_CONFIRM_MS 60000u
#endif

#ifndef PICO_PSRAM_PROBE_MIN_SYS_KHZ
#define PICO_PSRAM_PROBE_MIN_SYS_KHZ 150000u
#endif

#ifndef PICO_PSRAM_PROBE_MAX_SYS_KHZ
#define PICO_PSRAM_PROBE_MAX_SYS_KHZ 300000u
#endif

#ifndef PICO_UMAC_VREG_VOLTAGE
#define PICO_UMAC_VREG_VOLTAGE VREG_VOLTAGE_1_10
#endif

#ifndef PICO_PSRAM_PROBE_FLASH_PRESSURE
#define PICO_PSRAM_PROBE_FLASH_PRESSURE 1
#endif

#define PROBE_MIN_DIV 2u
#define PROBE_MAX_DIV 8u
#define FLASH_PRESSURE_WORDS 16384u

struct stress_state {
        uint8_t *base;
        uint32_t bytes;
        volatile uint32_t ready;
        volatile uint32_t stop;
        volatile uint32_t test_half;
        volatile uint32_t stream_ticks;
        volatile uint32_t stream_crc;
        volatile uint32_t flash_ticks0;
        volatile uint32_t flash_ticks1;
        volatile uint32_t flash_crc0;
        volatile uint32_t flash_crc1;
        volatile uint32_t error;
        volatile uint32_t fail_pass;
        volatile uint32_t fail_phase;
        volatile uint32_t fail_addr;
        volatile uint32_t fail_expected;
        volatile uint32_t fail_actual;
};

struct probe_candidate {
        bool valid;
        uint32_t sys_khz;
        uint32_t div;
        uint32_t psram_hz;
};

static struct stress_state stress;

#if PICO_PSRAM_PROBE_FLASH_PRESSURE
/*
 * Keep this table and function in flash/XIP.  The original probe's hot paths
 * run from SRAM, which misses the QMI flash+PSRAM contention seen by Musashi.
 */
static const uint32_t flash_pressure_table[FLASH_PRESSURE_WORDS]
        __attribute__((aligned(4096), used)) = {
                [0] = 0x6d2b79f5u,
                [1024] = 0x1b873593u,
                [4096] = 0x85ebca6bu,
                [8192] = 0xc2b2ae35u,
                [12288] = 0x27d4eb2fu,
                [FLASH_PRESSURE_WORDS - 1u] = 0x165667b1u,
        };

static uint32_t __attribute__((noinline)) flash_pressure_step(uint32_t seed)
{
        volatile const uint32_t *table = flash_pressure_table;
        uint32_t x = seed * 1664525u + 1013904223u;
        uint32_t acc = x ^ 0x9e3779b9u;

        for (uint32_t i = 0; i < 32u; i++) {
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                acc ^= table[(x + i * 1021u) & (FLASH_PRESSURE_WORDS - 1u)];
                acc = (acc << 5) | (acc >> 27);
        }

        return acc;
}
#endif

static uint32_t __not_in_flash_func(mix32)(uint32_t x)
{
        x ^= x >> 16;
        x *= 0x7feb352du;
        x ^= x >> 15;
        x *= 0x846ca68bu;
        x ^= x >> 16;
        return x;
}

static uint32_t __not_in_flash_func(pattern32)(uint32_t word_index,
                                               uint32_t pass)
{
        return mix32(word_index ^ (pass * 0x9e3779b9u)) ^
               (0xa5a50000u | (pass & 0xffffu));
}

static void __not_in_flash_func(record_error)(uint32_t pass,
                                              uint32_t phase,
                                              uint32_t addr,
                                              uint32_t expected,
                                              uint32_t actual)
{
        if (!stress.error) {
                stress.fail_pass = pass;
                stress.fail_phase = phase;
                stress.fail_addr = addr;
                stress.fail_expected = expected;
                stress.fail_actual = actual;
                stress.error = 1;
        }
        stress.stop = 1;
}

static void __not_in_flash_func(stream_core1)(void)
{
        uint32_t acc = 0x13579bdfu;

        stress.ready = 1;
        while (!stress.stop) {
                uint32_t half = (stress.test_half ^ 1u) & 1u;
                uint32_t half_bytes = stress.bytes / 2u;
                volatile uint32_t *p =
                        (volatile uint32_t *)(stress.base + half * half_bytes);
                uint32_t words = half_bytes / sizeof(uint32_t);

                for (uint32_t i = 0; i < words && !stress.stop; i += 16u) {
                        acc ^= mix32(p[i] + i + stress.stream_ticks);
#if PICO_PSRAM_PROBE_FLASH_PRESSURE
                        if ((i & 0x3fu) == 0) {
                                acc ^= flash_pressure_step(i ^ stress.stream_ticks ^
                                                           0x51000000u);
                                stress.flash_ticks1++;
                        }
#endif
                        if ((i & 0x3ffu) == 0)
                                stress.stream_ticks++;
                }
        }

        stress.stream_crc = acc;
#if PICO_PSRAM_PROBE_FLASH_PRESSURE
        stress.flash_crc1 = acc;
#endif
        while (true)
                tight_loop_contents();
}

static bool __not_in_flash_func(stress_one_pass)(uint32_t pass)
{
        uint32_t half = pass & 1u;
        uint32_t half_bytes = stress.bytes / 2u;
        uint32_t words = half_bytes / sizeof(uint32_t);
        uint32_t word_base = half * words;
        volatile uint32_t *p =
                (volatile uint32_t *)(stress.base + half * half_bytes);
        volatile uint8_t *b = (volatile uint8_t *)(stress.base + half * half_bytes);
#if PICO_PSRAM_PROBE_FLASH_PRESSURE
        uint32_t flash_acc = pass ^ 0xc0010000u;
        uint32_t flash_ticks = 0;
#endif

        stress.test_half = half;
        __compiler_memory_barrier();

        for (uint32_t i = 0; i < words && !stress.stop; i++) {
                p[i] = pattern32(word_base + i, pass);
#if PICO_PSRAM_PROBE_FLASH_PRESSURE
                if ((i & 0x3fu) == 0) {
                        flash_acc ^= flash_pressure_step(i ^ pass ^ 0x10000000u);
                        flash_ticks++;
                }
#endif
        }
        __compiler_memory_barrier();
        for (uint32_t i = 0; i < words && !stress.stop; i++) {
                uint32_t expected = pattern32(word_base + i, pass);
                uint32_t actual = p[i];

#if PICO_PSRAM_PROBE_FLASH_PRESSURE
                if ((i & 0x3fu) == 0) {
                        flash_acc ^= flash_pressure_step(i ^ pass ^ 0x20000000u);
                        flash_ticks++;
                }
#endif
                if (actual != expected) {
                        record_error(pass, 1u, half * half_bytes + i * 4u,
                                     expected, actual);
#if PICO_PSRAM_PROBE_FLASH_PRESSURE
                        stress.flash_crc0 ^= flash_acc;
                        stress.flash_ticks0 += flash_ticks;
#endif
                        return false;
                }
        }

        for (uint32_t i = 0; i < words && !stress.stop; i++) {
                p[i] = ~pattern32(word_base + i, pass ^ 0x55aa55aau);
#if PICO_PSRAM_PROBE_FLASH_PRESSURE
                if ((i & 0x3fu) == 0) {
                        flash_acc ^= flash_pressure_step(i ^ pass ^ 0x30000000u);
                        flash_ticks++;
                }
#endif
        }
        __compiler_memory_barrier();
        for (uint32_t i = 0; i < words && !stress.stop; i++) {
                uint32_t expected = ~pattern32(word_base + i, pass ^ 0x55aa55aau);
                uint32_t actual = p[i];

#if PICO_PSRAM_PROBE_FLASH_PRESSURE
                if ((i & 0x3fu) == 0) {
                        flash_acc ^= flash_pressure_step(i ^ pass ^ 0x40000000u);
                        flash_ticks++;
                }
#endif
                if (actual != expected) {
                        record_error(pass, 2u, half * half_bytes + i * 4u,
                                     expected, actual);
#if PICO_PSRAM_PROBE_FLASH_PRESSURE
                        stress.flash_crc0 ^= flash_acc;
                        stress.flash_ticks0 += flash_ticks;
#endif
                        return false;
                }
        }

        for (uint32_t i = pass & 0xffu; i < half_bytes && !stress.stop; i += 251u)
                b[i] = (uint8_t)mix32(i ^ pass);
        __compiler_memory_barrier();
        for (uint32_t i = pass & 0xffu; i < half_bytes && !stress.stop; i += 251u) {
                uint8_t expected = (uint8_t)mix32(i ^ pass);
                uint8_t actual = b[i];

                if (actual != expected) {
                        record_error(pass, 3u, half * half_bytes + i,
                                     expected, actual);
#if PICO_PSRAM_PROBE_FLASH_PRESSURE
                        stress.flash_crc0 ^= flash_acc;
                        stress.flash_ticks0 += flash_ticks;
#endif
                        return false;
                }
        }

#if PICO_PSRAM_PROBE_FLASH_PRESSURE
        stress.flash_crc0 ^= flash_acc;
        stress.flash_ticks0 += flash_ticks;
#endif
        return !stress.error;
}

static bool run_stress(uint8_t *base, uint32_t bytes, uint32_t duration_ms,
                       uint32_t *passes_out, uint32_t *stream_ticks_out)
{
        memset(&stress, 0, sizeof(stress));
        stress.base = base;
        stress.bytes = bytes & ~7u;
        __compiler_memory_barrier();

        multicore_reset_core1();
        sleep_ms(1);
        multicore_launch_core1(stream_core1);

        absolute_time_t deadline = make_timeout_time_ms(1000);
        while (!stress.ready && !time_reached(deadline))
                tight_loop_contents();
        if (!stress.ready) {
                multicore_reset_core1();
                return false;
        }

        deadline = make_timeout_time_ms(1000);
        while (stress.stream_ticks < 4u && !time_reached(deadline))
                tight_loop_contents();
        if (stress.stream_ticks < 4u) {
                stress.stop = 1;
                sleep_ms(5);
                multicore_reset_core1();
                return false;
        }

        deadline = make_timeout_time_ms(duration_ms);
        uint32_t passes = 0;
        while (!time_reached(deadline) && !stress.error) {
                if (!stress_one_pass(passes))
                        break;
                passes++;
        }

        stress.stop = 1;
        sleep_ms(5);
        multicore_reset_core1();

        *passes_out = passes;
        *stream_ticks_out = stress.stream_ticks;
        return !stress.error;
}

static bool set_probe_sys_clock(uint32_t sys_khz, bool psram_ready)
{
        if (psram_ready)
                psram_set_sck_divider(PROBE_MAX_DIV);

        psram_prepare_flash_qmi_for_sys_clock(sys_khz * 1000u);
        if (!set_sys_clock_khz(sys_khz, false))
                return false;
        psram_set_qmi_timing();

        if (psram_ready)
                psram_set_sck_divider(PROBE_MAX_DIV);
        return true;
}

static void print_result(const char *kind, bool pass, uint32_t sys_khz,
                         uint32_t div, uint32_t duration_ms,
                         uint32_t passes, uint32_t stream_ticks)
{
        uint32_t sys_hz = sys_khz * 1000u;
        uint32_t psram_hz = psram_effective_sck_hz_for_divider(sys_hz, div);

        printf("%s %s sys=%u psram=%u div=%u ms=%u passes=%u stream=%u",
               kind, pass ? "PASS" : "FAIL",
               (unsigned int)sys_hz,
               (unsigned int)psram_hz,
               (unsigned int)div,
               (unsigned int)duration_ms,
               (unsigned int)passes,
               (unsigned int)stream_ticks);
#if PICO_PSRAM_PROBE_FLASH_PRESSURE
        printf(" flash=%u",
               (unsigned int)(stress.flash_ticks0 + stress.flash_ticks1));
#endif
        if (!pass && stress.error) {
                printf(" fail_pass=%u phase=%u addr=0x%06x expected=0x%08x actual=0x%08x",
                       (unsigned int)stress.fail_pass,
                       (unsigned int)stress.fail_phase,
                       (unsigned int)stress.fail_addr,
                       (unsigned int)stress.fail_expected,
                       (unsigned int)stress.fail_actual);
        }
        printf("\n");
}

static bool test_candidate(uint8_t *base, uint32_t bytes, uint32_t sys_khz,
                           uint32_t div, uint32_t duration_ms, const char *kind)
{
        uint32_t passes = 0;
        uint32_t stream_ticks = 0;

        if (!set_probe_sys_clock(sys_khz, true)) {
                printf("%s SKIP sys=%u div=%u reason=unattainable\n",
                       kind, (unsigned int)(sys_khz * 1000u), (unsigned int)div);
                return false;
        }

        psram_set_sck_divider(div);
        bool pass = run_stress(base, bytes, duration_ms, &passes, &stream_ticks);
        print_result(kind, pass, sys_khz, div, duration_ms, passes, stream_ticks);
        return pass;
}

static void maybe_update_best(struct probe_candidate *best_cpu,
                              struct probe_candidate *best_psram,
                              uint32_t sys_khz, uint32_t div)
{
        uint32_t psram_hz =
                psram_effective_sck_hz_for_divider(sys_khz * 1000u, div);

        if (!best_cpu->valid || sys_khz > best_cpu->sys_khz ||
            (sys_khz == best_cpu->sys_khz && psram_hz > best_cpu->psram_hz)) {
                best_cpu->valid = true;
                best_cpu->sys_khz = sys_khz;
                best_cpu->div = div;
                best_cpu->psram_hz = psram_hz;
        }

        if (!best_psram->valid || psram_hz > best_psram->psram_hz ||
            (psram_hz == best_psram->psram_hz && sys_khz > best_psram->sys_khz)) {
                best_psram->valid = true;
                best_psram->sys_khz = sys_khz;
                best_psram->div = div;
                best_psram->psram_hz = psram_hz;
        }
}

int main(void)
{
        vreg_set_voltage(PICO_UMAC_VREG_VOLTAGE);
        sleep_ms(2);
        set_probe_sys_clock(150000u, false);
        stdio_init_all();
        sleep_ms(1000);

        printf("PSRAM_PROBE boot default_sys=%u vreg=%u quick_ms=%u confirm_ms=%u min_sys_khz=%u max_sys_khz=%u\n",
               (unsigned int)clock_get_hz(clk_sys),
               (unsigned int)vreg_get_voltage(),
               (unsigned int)PICO_PSRAM_PROBE_QUICK_MS,
               (unsigned int)PICO_PSRAM_PROBE_CONFIRM_MS,
               (unsigned int)PICO_PSRAM_PROBE_MIN_SYS_KHZ,
               (unsigned int)PICO_PSRAM_PROBE_MAX_SYS_KHZ);
        printf("PSRAM_PROBE flash_pressure=%u\n",
               (unsigned int)PICO_PSRAM_PROBE_FLASH_PRESSURE);

        size_t detected = psram_init(GPIO_PSRAM_CS);
        printf("PSRAM_PROBE detected=%u flash_target=%u psram_target=%u\n",
               (unsigned int)detected,
               (unsigned int)PICO_UMAC_FLASH_TARGET_SCK_HZ,
               (unsigned int)psram_target_sck_hz());
        if (!detected) {
                printf("PSRAM_PROBE done status=no_psram\n");
                while (true)
                        tight_loop_contents();
        }

        uint32_t bytes = detected < PICO_PSRAM_PROBE_BYTES
                ? (uint32_t)detected
                : (uint32_t)PICO_PSRAM_PROBE_BYTES;
        bytes &= ~7u;

        const uint32_t sys_candidates_khz[] = {
                150000u, 180000u, 200000u, 216000u, 225000u, 240000u,
                250000u, 264000u, 276000u, 288000u, 300000u, 312000u,
                315000u,
                324000u, 336000u, 348000u, 360000u
        };
        struct probe_candidate best_cpu = {0};
        struct probe_candidate best_psram = {0};

        printf("PSRAM_PROBE sweep_begin bytes=%u\n", (unsigned int)bytes);
        for (size_t si = 0; si < sizeof(sys_candidates_khz) / sizeof(sys_candidates_khz[0]); si++) {
                uint32_t sys_khz = sys_candidates_khz[si];
                bool any_pass = false;

                if (sys_khz < PICO_PSRAM_PROBE_MIN_SYS_KHZ ||
                    sys_khz > PICO_PSRAM_PROBE_MAX_SYS_KHZ)
                        continue;

                for (int div = (int)PROBE_MAX_DIV; div >= (int)PROBE_MIN_DIV; div--) {
                        bool pass = test_candidate((uint8_t *)PSRAM_LOCATION, bytes,
                                                   sys_khz, (uint32_t)div,
                                                   PICO_PSRAM_PROBE_QUICK_MS,
                                                   "RESULT");
                        if (pass) {
                                any_pass = true;
                                maybe_update_best(&best_cpu, &best_psram,
                                                  sys_khz, (uint32_t)div);
                        } else {
                                break;
                        }
                }

                if (!any_pass) {
                        printf("PSRAM_PROBE stop no_pass_sys=%u\n",
                               (unsigned int)(sys_khz * 1000u));
                        break;
                }
        }

        if (best_cpu.valid) {
                printf("SUMMARY quick_best_cpu sys=%u psram=%u div=%u\n",
                       (unsigned int)(best_cpu.sys_khz * 1000u),
                       (unsigned int)best_cpu.psram_hz,
                       (unsigned int)best_cpu.div);
        }
        if (best_psram.valid) {
                printf("SUMMARY quick_best_psram sys=%u psram=%u div=%u\n",
                       (unsigned int)(best_psram.sys_khz * 1000u),
                       (unsigned int)best_psram.psram_hz,
                       (unsigned int)best_psram.div);
        }

        if (best_cpu.valid) {
                (void)test_candidate((uint8_t *)PSRAM_LOCATION, bytes,
                                     best_cpu.sys_khz, best_cpu.div,
                                     PICO_PSRAM_PROBE_CONFIRM_MS,
                                     "CONFIRM_CPU");
        }
        if (best_psram.valid &&
            (!best_cpu.valid ||
             best_psram.sys_khz != best_cpu.sys_khz ||
             best_psram.div != best_cpu.div)) {
                (void)test_candidate((uint8_t *)PSRAM_LOCATION, bytes,
                                     best_psram.sys_khz, best_psram.div,
                                     PICO_PSRAM_PROBE_CONFIRM_MS,
                                     "CONFIRM_PSRAM");
        }

        printf("PSRAM_PROBE done\n");
        while (true)
                tight_loop_contents();
}
