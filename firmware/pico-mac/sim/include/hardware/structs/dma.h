/*
 * Stand-in for hardware/structs/dma.h on the virtual board (RP2350 DMA, 16 channels).
 *
 * dma_hw is a host struct (sim_dma_regs). Every access through the dma_hw macro first calls sim_hw_access(), which
 * calls sim_dma_sync_regs() (sim/hal/sim_dma.c): that applies register writes the firmware made since the last
 * access and refreshes the read-only views (intr, ints0..3, ch[n].* live values, BUSY).
 *
 * Differences from the real block:
 *   - address registers are uintptr_t wide, because DMA addresses are host pointers on the PC;
 *   - a plain struct cannot see a write that stores the value already there. For the W1C interrupt status
 *     registers the IRQ dispatcher calls sim_dma_isr_done() after a handler returns, which acknowledges what the
 *     handler was entered for (see sim_piodma.h). For the trigger aliases, a store of the current value is missed:
 *     use the dma_* functions (they act directly) rather than poking trigger registers.
 */
#ifndef _HARDWARE_STRUCTS_DMA_H
#define _HARDWARE_STRUCTS_DMA_H

#include "pico.h"
#include "hardware/regs/dma.h"
#include "hardware/regs/dreq.h"
#include "hardware/regs/intctrl.h"

typedef volatile uintptr_t sim_dma_addr_reg_t;

typedef struct {
        sim_dma_addr_reg_t read_addr;
        sim_dma_addr_reg_t write_addr;
        io_rw_32 transfer_count;
        io_rw_32 ctrl_trig;
        io_rw_32 al1_ctrl;
        sim_dma_addr_reg_t al1_read_addr;
        sim_dma_addr_reg_t al1_write_addr;
        io_rw_32 al1_transfer_count_trig;
        io_rw_32 al2_ctrl;
        io_rw_32 al2_transfer_count;
        sim_dma_addr_reg_t al2_read_addr;
        sim_dma_addr_reg_t al2_write_addr_trig;
        io_rw_32 al3_ctrl;
        sim_dma_addr_reg_t al3_write_addr;
        io_rw_32 al3_transfer_count;
        sim_dma_addr_reg_t al3_read_addr_trig;
} dma_channel_hw_t;

typedef struct {
        io_rw_32 inte;
        io_rw_32 intf;
        io_rw_32 ints;
        uint32_t _pad;
} dma_irq_ctrl_hw_t;

typedef struct {
        dma_channel_hw_t ch[NUM_DMA_CHANNELS];
        io_rw_32 intr;
        union {
                struct {
                        io_rw_32 inte0;
                        io_rw_32 intf0;
                        io_rw_32 ints0;
                        uint32_t _pad0;
                        io_rw_32 inte1;
                        io_rw_32 intf1;
                        io_rw_32 ints1;
                        uint32_t _pad1;
                        io_rw_32 inte2;
                        io_rw_32 intf2;
                        io_rw_32 ints2;
                        uint32_t _pad2;
                        io_rw_32 inte3;
                        io_rw_32 intf3;
                        io_rw_32 ints3;
                        uint32_t _pad3;
                };
                dma_irq_ctrl_hw_t irq_ctrl[NUM_DMA_IRQS];
        };
        io_rw_32 timer[NUM_DMA_TIMERS];
        io_wo_32 multi_channel_trigger;
        io_rw_32 sniff_ctrl;
        io_rw_32 sniff_data;
        io_ro_32 fifo_levels;
        io_wo_32 abort;
        io_ro_32 n_channels;
} dma_hw_t;

#ifdef __cplusplus
extern "C" {
#endif
extern dma_hw_t sim_dma_regs;
#ifdef __cplusplus
}
#endif

#define dma_hw SIM_HW_ACCESS(&sim_dma_regs)

#endif
