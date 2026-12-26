/* Stand-in for hardware/structs/sio.h. sio_hw is a host struct; sim_hw_access() applies the write-only
 * set/clr/togl registers and refreshes gpio_in / cpuid before each access (sim/hal/sim_gpio.c). */
#ifndef _HARDWARE_STRUCTS_SIO_H
#define _HARDWARE_STRUCTS_SIO_H

#include "pico.h"
#include "hardware/address_mapped.h"

typedef struct {
        io_ro_32 cpuid;
        io_ro_32 gpio_in;
        io_ro_32 gpio_hi_in;
        uint32_t _pad0;
        io_rw_32 gpio_out;
        io_rw_32 gpio_hi_out;
        io_wo_32 gpio_set;
        io_wo_32 gpio_hi_set;
        io_wo_32 gpio_clr;
        io_wo_32 gpio_hi_clr;
        io_wo_32 gpio_togl;
        io_wo_32 gpio_hi_togl;
        io_rw_32 gpio_oe;
        io_rw_32 gpio_hi_oe;
        io_wo_32 gpio_oe_set;
        io_wo_32 gpio_hi_oe_set;
        io_wo_32 gpio_oe_clr;
        io_wo_32 gpio_hi_oe_clr;
        io_wo_32 gpio_oe_togl;
        io_wo_32 gpio_hi_oe_togl;
        io_ro_32 fifo_st;
        io_wo_32 fifo_wr;
        io_ro_32 fifo_rd;
        io_ro_32 spinlock_st;
} sio_hw_t;

#ifdef __cplusplus
extern "C" {
#endif
extern sio_hw_t sim_sio_regs;
#ifdef __cplusplus
}
#endif
#define sio_hw SIM_HW_ACCESS(&sim_sio_regs)

#endif
