/* Stand-in for pico/time.h: host monotonic time (sim_now_ns), sleeps service the calling core's IRQs. */
#ifndef _PICO_TIME_H
#define _PICO_TIME_H

#include "pico.h"

typedef uint64_t absolute_time_t;

#ifdef __cplusplus
extern "C" {
#endif
uint64_t time_us_64(void);
static inline uint32_t time_us_32(void) { return (uint32_t)time_us_64(); }
static inline absolute_time_t get_absolute_time(void) { return time_us_64(); }
static inline uint64_t to_us_since_boot(absolute_time_t t) { return t; }
static inline uint32_t to_ms_since_boot(absolute_time_t t) { return (uint32_t)(t / 1000u); }
static inline void update_us_since_boot(absolute_time_t *t, uint64_t us) { *t = us; }
static inline absolute_time_t from_us_since_boot(uint64_t us) { return us; }
static inline int64_t absolute_time_diff_us(absolute_time_t from, absolute_time_t to) { return (int64_t)(to - from); }
static inline absolute_time_t delayed_by_us(absolute_time_t t, uint64_t us) { return t + us; }
static inline absolute_time_t delayed_by_ms(absolute_time_t t, uint32_t ms) { return t + (uint64_t)ms * 1000u; }
static inline absolute_time_t make_timeout_time_us(uint64_t us) { return time_us_64() + us; }
static inline absolute_time_t make_timeout_time_ms(uint32_t ms) { return time_us_64() + (uint64_t)ms * 1000u; }
bool time_reached(absolute_time_t t);
static inline bool is_nil_time(absolute_time_t t) { return t == 0; }
#define nil_time ((absolute_time_t)0)
#define at_the_end_of_time ((absolute_time_t)UINT64_MAX)
void sleep_us(uint64_t us);
void sleep_ms(uint32_t ms);
void sleep_until(absolute_time_t t);
void busy_wait_us(uint64_t us);
void busy_wait_us_32(uint32_t us);
void busy_wait_ms(uint32_t ms);
/* pico/platform.h in the real SDK; here for src/video_ls060.c lcd_wait_ns() (firmware patch 2026-12-02). */
void busy_wait_at_least_cycles(uint32_t minimum_cycles);
void busy_wait_until(absolute_time_t t);
#ifdef __cplusplus
}
#endif
#endif
