/* stand-in for the Pico SDK, for the test program on the Pi (sim.c) */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdatomic.h>
uint64_t time_us_64(void);
static inline uint32_t time_us_32(void) { return (uint32_t)time_us_64(); }
void sleep_us(uint64_t us);
typedef uint64_t absolute_time_t;
static inline absolute_time_t get_absolute_time(void) { return time_us_64(); }
static inline uint32_t to_ms_since_boot(absolute_time_t t) { return (uint32_t)(t / 1000); }
static inline void tight_loop_contents(void) { sleep_us(20); }
void gpio_put(unsigned pin, bool v);
static inline bool gpio_get(unsigned pin) { (void)pin; return true; }
static inline void gpio_set_function(unsigned p, int f) { (void)p; (void)f; }
#define GPIO_FUNC_I2C 0
#define PICO_DEFAULT_I2C_SDA_PIN 4
#define PICO_DEFAULT_I2C_SCL_PIN 5
#define __not_in_flash_func(f) f
static inline void busy_wait_us_32(uint32_t us) { sleep_us(us); }
