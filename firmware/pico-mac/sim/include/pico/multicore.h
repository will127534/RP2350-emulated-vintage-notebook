/* Stand-in for pico/multicore.h: core 1 is a host thread. */
#ifndef _PICO_MULTICORE_H
#define _PICO_MULTICORE_H

#include "pico.h"
#include "pico/time.h"

#ifdef __cplusplus
extern "C" {
#endif
void multicore_reset_core1(void);
void multicore_launch_core1(void (*entry)(void));
bool multicore_fifo_rvalid(void);
bool multicore_fifo_wready(void);
void multicore_fifo_push_blocking(uint32_t data);
uint32_t multicore_fifo_pop_blocking(void);
void multicore_fifo_drain(void);
#ifdef __cplusplus
}
#endif
#endif
