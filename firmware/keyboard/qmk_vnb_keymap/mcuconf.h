#pragma once
#include_next <mcuconf.h>
/* TIM2 goes to the backlight; the system tick moves to TIM3 (16 bit, see chconf.h) */
#undef STM32_PWM_USE_TIM2
#define STM32_PWM_USE_TIM2 TRUE
#undef STM32_ST_USE_TIMER
#define STM32_ST_USE_TIMER 3
