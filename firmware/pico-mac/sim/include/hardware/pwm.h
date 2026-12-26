/* Stand-in for hardware/pwm.h (RP2350: 12 slices, GPIO n -> slice (n >> 1) % 12, channel n & 1). */
#ifndef _HARDWARE_PWM_H
#define _HARDWARE_PWM_H

#include "pico.h"

typedef struct { uint32_t csr; uint32_t div; uint32_t top; } pwm_config;
enum pwm_chan { PWM_CHAN_A = 0, PWM_CHAN_B = 1 };
enum pwm_clkdiv_mode { PWM_DIV_FREE_RUNNING = 0, PWM_DIV_B_HIGH, PWM_DIV_B_RISING, PWM_DIV_B_FALLING };

static inline uint pwm_gpio_to_slice_num(uint gpio) { return (gpio >> 1u) % 12u; }
static inline uint pwm_gpio_to_channel(uint gpio) { return gpio & 1u; }

#ifdef __cplusplus
extern "C" {
#endif
pwm_config pwm_get_default_config(void);
static inline void pwm_config_set_wrap(pwm_config *c, uint16_t wrap) { c->top = wrap; }
static inline void pwm_config_set_clkdiv_int_frac(pwm_config *c, uint8_t integer, uint8_t fract)
{ c->div = ((uint32_t)integer << 4) | (fract & 0xfu); }
static inline void pwm_config_set_clkdiv_int_frac4(pwm_config *c, uint8_t integer, uint8_t fract)
{ pwm_config_set_clkdiv_int_frac(c, integer, fract); }
static inline void pwm_config_set_clkdiv_int(pwm_config *c, uint div) { c->div = (uint32_t)div << 4; }
static inline void pwm_config_set_clkdiv(pwm_config *c, float div) { c->div = (uint32_t)(div * 16.0f); }
static inline void pwm_config_set_phase_correct(pwm_config *c, bool pc) { c->csr = (c->csr & ~2u) | (pc ? 2u : 0u); }
void pwm_init(uint slice_num, pwm_config *c, bool start);
void pwm_set_wrap(uint slice_num, uint16_t wrap);
void pwm_set_chan_level(uint slice_num, uint chan, uint16_t level);
void pwm_set_gpio_level(uint gpio, uint16_t level);
void pwm_set_enabled(uint slice_num, bool enabled);
void pwm_set_clkdiv_int_frac(uint slice_num, uint8_t integer, uint8_t fract);
#ifdef __cplusplus
}
#endif
#endif
