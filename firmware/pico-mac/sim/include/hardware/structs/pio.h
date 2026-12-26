/*
 * Stand-in for hardware/structs/pio.h on the virtual board (RP2350, PIO version 1).
 *
 * The three PIO blocks are host structs (sim_pio_hw[]). The emulator in sim/hal/sim_pio.c keeps the real state
 * machine state privately and mirrors the configuration registers (ctrl, sm[].clkdiv/execctrl/shiftctrl/pinctrl,
 * sm[].addr, instr_mem, gpiobase, fstat, flevel, fdebug, irq) into these structs whenever a pio_* function runs, so
 * firmware that reads them sees plausible values. Firmware must go through the pio_* functions to change anything:
 * direct register writes (including pio->txf[sm] = x) are not seen by the emulator. The address of txf[sm] is
 * meaningful: it is the DMA write target that the DMA model recognises (sim_pio_txf_addr()).
 *
 * pio0/pio1/pio2 are plain address constants (not SIM_HW_ACCESS-wrapped) so that "static PIO p = pio0;" compiles.
 */
#ifndef _HARDWARE_STRUCTS_PIO_H
#define _HARDWARE_STRUCTS_PIO_H

#include "pico.h"
#include "hardware/regs/pio.h"

typedef struct {
        io_rw_32 clkdiv;
        io_rw_32 execctrl;
        io_rw_32 shiftctrl;
        io_ro_32 addr;
        io_rw_32 instr;
        io_rw_32 pinctrl;
} pio_sm_hw_t;

typedef struct {
        io_rw_32 inte;
        io_rw_32 intf;
        io_ro_32 ints;
} pio_irq_ctrl_hw_t;

typedef struct pio_hw {
        io_rw_32 ctrl;
        io_ro_32 fstat;
        io_rw_32 fdebug;
        io_ro_32 flevel;
        io_wo_32 txf[NUM_PIO_STATE_MACHINES];
        io_ro_32 rxf[NUM_PIO_STATE_MACHINES];
        io_rw_32 irq;
        io_wo_32 irq_force;
        io_rw_32 input_sync_bypass;
        io_ro_32 dbg_padout;
        io_ro_32 dbg_padoe;
        io_ro_32 dbg_cfginfo;
        io_wo_32 instr_mem[32];
        pio_sm_hw_t sm[NUM_PIO_STATE_MACHINES];
        io_rw_32 rxf_putget[NUM_PIO_STATE_MACHINES][4];
        io_rw_32 gpiobase;
        io_ro_32 intr;
        union {
                struct {
                        io_rw_32 inte0;
                        io_rw_32 intf0;
                        io_ro_32 ints0;
                        io_rw_32 inte1;
                        io_rw_32 intf1;
                        io_ro_32 ints1;
                };
                pio_irq_ctrl_hw_t irq_ctrl[2];
        };
} pio_hw_t;

#ifdef __cplusplus
extern "C" {
#endif
extern pio_hw_t sim_pio_hw[NUM_PIOS];
#ifdef __cplusplus
}
#endif

#define pio0_hw (&sim_pio_hw[0])
#define pio1_hw (&sim_pio_hw[1])
#define pio2_hw (&sim_pio_hw[2])

#endif
