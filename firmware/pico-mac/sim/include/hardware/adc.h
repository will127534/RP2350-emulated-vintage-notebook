#ifndef _HARDWARE_ADC_H
#define _HARDWARE_ADC_H
/* Stand-in for the RP2350 ADC (src/power_monitor.c). No power-path model yet (README, known
 * limits): fixed readings for a running notebook. ADC6 (GPIO46, PWR_SW_SENSE = VSYS / 2): VSYS 3.8 V, switch on.
 * ADC0 / ADC7 (GPIO40 / GPIO47, VCELL_L / VCELL_R = cell x 0.680): both cells 3.8 V. 12-bit, 3.3 V reference. */
#include "pico.h"
static unsigned sim_adc_input;
static inline void adc_init(void) {}
static inline void adc_gpio_init(unsigned gpio) { (void)gpio; }
static inline void adc_select_input(unsigned input) { sim_adc_input = input; }
static inline uint16_t adc_read(void)
{
        uint32_t mv = sim_adc_input == 6u ? 1900u : (sim_adc_input == 0u || sim_adc_input == 7u) ? 2584u : 0u;
        return (uint16_t)(mv * 4095u / 3300u);
}
#endif
