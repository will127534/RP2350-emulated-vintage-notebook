/* Stand-in for hardware/structs/powman.h (reset cause and scratch registers only). */
#ifndef _HARDWARE_STRUCTS_POWMAN_H
#define _HARDWARE_STRUCTS_POWMAN_H
#include "pico.h"
#include "hardware/address_mapped.h"
#include "hardware/regs/powman.h"
typedef struct { io_rw_32 chip_reset; io_rw_32 scratch[8]; io_rw_32 boot[4]; } powman_hw_t;
#ifdef __cplusplus
extern "C" {
#endif
extern powman_hw_t sim_powman_regs;
#ifdef __cplusplus
}
#endif
#define powman_hw SIM_HW_ACCESS(&sim_powman_regs)
#endif
