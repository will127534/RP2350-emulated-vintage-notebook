#ifndef MICROPY_INCLUDED_RP2_MACHINE_PSRAM_H
#define MICROPY_INCLUDED_RP2_MACHINE_PSRAM_H

#include "pico/stdlib.h"

#define PSRAM_LOCATION _u(0x11000000)

void psram_prepare_flash_qmi_for_sys_clock(uint32_t sys_hz);
void psram_set_qmi_timing(void);
void psram_set_target_sck_hz(uint32_t target_hz);
void psram_set_sck_divider(uint32_t clkdiv);
uint32_t psram_target_sck_hz(void);
uint32_t psram_effective_sck_hz(void);
uint32_t psram_effective_sck_hz_for_divider(uint32_t sys_hz, uint32_t clkdiv);
uint32_t psram_current_clkdiv(void);
size_t psram_init(uint cs_pin);

#endif
