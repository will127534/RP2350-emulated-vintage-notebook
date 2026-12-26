/* Stand-in for pico/stdlib.h. */
#ifndef _PICO_STDLIB_H
#define _PICO_STDLIB_H

#include <stdio.h>
#include "pico.h"
#include "pico/time.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"

#define PICO_OK 0
#define PICO_ERROR_NONE 0
#define PICO_ERROR_GENERIC -1
#define PICO_ERROR_TIMEOUT -2
#define PICO_ERROR_NO_DATA -3
#define PICO_ERROR_NOT_PERMITTED -4
#define PICO_ERROR_INVALID_ARG -5
#define PICO_ERROR_IO -6

#ifdef __cplusplus
extern "C" {
#endif
bool stdio_init_all(void);
int getchar_timeout_us(uint32_t timeout_us);
bool set_sys_clock_khz(uint32_t freq_khz, bool required);
void setup_default_uart(void);
#ifdef __cplusplus
}
#endif
#endif
