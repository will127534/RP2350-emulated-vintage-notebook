/* Stand-in for hardware/clocks.h. clk_sys follows set_sys_clock_khz(); PIO/PWM timing uses it. */
#ifndef _HARDWARE_CLOCKS_H
#define _HARDWARE_CLOCKS_H

#include "pico.h"

typedef enum clock_num {
        clk_gpout0 = 0, clk_gpout1, clk_gpout2, clk_gpout3, clk_ref, clk_sys, clk_peri, clk_hstx, clk_usb, clk_adc,
        CLK_COUNT
} clock_num_t;
typedef clock_num_t clock_handle_t;

#ifdef __cplusplus
extern "C" {
#endif
uint32_t clock_get_hz(clock_handle_t clock);
bool set_sys_clock_khz(uint32_t freq_khz, bool required);
#ifdef __cplusplus
}
#endif
#endif
