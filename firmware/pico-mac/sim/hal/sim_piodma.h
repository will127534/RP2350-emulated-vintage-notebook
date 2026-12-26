/*
 * Virtual board: extra interface of the PIO emulator (sim_pio.c) and the DMA model (sim_dma.c), beyond sim.h.
 *
 * Hooks for the IRQ dispatcher / register access layer:
 *   sim_dma_sync_regs()     call from every SIM_HW_ACCESS (sim_hw_access()). Applies firmware writes to dma_hw
 *                           registers made since the last call (W1C on intr/ints0..3, direct writes to ch[n]
 *                           address/count/ctrl and their trigger aliases, multi_channel_trigger, abort) and
 *                           refreshes the read views (intr, ints0..3, ch[n] live values incl. BUSY). Cheap when
 *                           nothing changed (no lock taken).
 *   sim_dma_irq_pending(n)  is DMA IRQ line n asserted (level: intr & inte_n | intf_n)? A true result also takes
 *                           the "handler entry" snapshot used by sim_dma_isr_done(); call it right before running
 *                           the handler (or call sim_dma_isr_begin(n) explicitly).
 *   sim_dma_isr_begin(n)    take the handler-entry snapshot explicitly.
 *   sim_dma_isr_done(n)     after the DMA_IRQ_n handler returns: the channels that were pending on line n at the
 *                           snapshot are acknowledged (their intr bit cleared), unless that channel completed again
 *                           after the snapshot. This stands in for "dma_hw->intsN = bit" writes that the struct
 *                           cannot see (value written == value read).
 *   n may be the line index 0..3 or the IRQ number DMA_IRQ_0..DMA_IRQ_3.
 *
 * Hook for the GPIO model:
 *   sim_pio_event_time_ns() while the PIO emulator is calling sim_gpio_set_peri_out() from inside a catch-up run,
 *                           returns true and the simulated time of the PIO cycle that changed the pin (the run
 *                           covers up to a few microseconds; every change in it would otherwise carry the same
 *                           wall-clock time). Returns false outside a run; use sim_now_ns() then.
 */
#ifndef SIM_PIODMA_H
#define SIM_PIODMA_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- DMA hooks (sim_dma.c) */
void sim_dma_sync_regs(void);
bool sim_dma_irq_pending(unsigned irq);
void sim_dma_isr_begin(unsigned irq);
void sim_dma_isr_done(unsigned irq);

/* ---------------------------------------------------------------- PIO hooks (sim_pio.c) */
bool sim_pio_event_time_ns(uint64_t *t_ns);
/* Total state-machine cycles executed so far (all SMs; delay and stall cycles included). For statistics. */
uint64_t sim_pio_total_sm_cycles(void);
/* Number of catch-ups that hit the 2 ms cap (simulated time dropped). */
uint64_t sim_pio_capped_runs(void);

/* ---------------------------------------------------------------- PIO <-> DMA internals */
/* Bring every enabled SM up to sim_now_ns() (no-op if a run is already in progress on this call chain). The
 * pio_* / dma_* functions call this before changing state that a running SM can observe. */
void     sim_pio_sync_now(void);
/* RX FIFO access for the DMA model (DREQ_PIOx_RXy). */
bool     sim_pio_rxf_pop(unsigned pio_index, unsigned sm, uint32_t *word);
unsigned sim_pio_rxf_level(unsigned pio_index, unsigned sm);
bool     sim_pio_rxf_addr(const volatile void *addr, unsigned *pio_index, unsigned *sm);
/* Bit d set = some busy DMA channel is paced by DREQ d (d < 24, the PIO DREQs). The PIO emulator calls
 * sim_dma_dreq_kick(d) when it pops a TX FIFO / pushes an RX FIFO whose DREQ bit is set, so DMA refills the FIFO
 * within the same PIO cycle instead of at the next sim_dma_service(). */
extern volatile uint32_t sim_dma_pio_dreq_mask;
void sim_dma_dreq_kick(unsigned dreq);

#ifdef __cplusplus
}
#endif
#endif
