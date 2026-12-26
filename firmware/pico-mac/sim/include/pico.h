/*
 * Stand-in for the Pico SDK's pico.h, for the host (PC) build of the firmware on the virtual notebook board.
 * Only what the firmware sources use is provided. Register blocks are host structs; every access through a
 * *_hw macro first calls the simulator (SIM_HW_ACCESS), which applies pending writes, refreshes read-only
 * fields and delivers pending interrupts at that point, like an instruction boundary on the real core.
 */
#ifndef _PICO_H
#define _PICO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef PICO_SIM
#define PICO_SIM 1
#endif

/* Board header (boards/<PICO_BOARD>.h) uses these CMake hooks; they are no-ops in C. */
#define pico_board_cmake_set(var, value)
#define pico_board_cmake_set_default(var, value)
#ifdef SIM_BOARD_HEADER
#include SIM_BOARD_HEADER
#endif

#ifndef PICO_RP2350
#define PICO_RP2350 1
#endif
#ifndef PICO_RP2040
#define PICO_RP2040 0
#endif
#ifndef PICO_NO_HARDWARE
#define PICO_NO_HARDWARE 0
#endif

#include "hardware/platform_defs.h"     /* from the real SDK (pure #defines) */

typedef unsigned int uint;

typedef volatile uint32_t io_rw_32;
typedef const volatile uint32_t io_ro_32;
typedef volatile uint32_t io_wo_32;
typedef volatile uint16_t io_rw_16;
typedef volatile uint8_t io_rw_8;

/* Function attributes: placement does not matter on the host. */
#define __not_in_flash_func(name) name
#define __no_inline_not_in_flash_func(name) __attribute__((noinline)) name
#define __time_critical_func(name) name
#define __not_in_flash(group)
#define __in_flash(group)
#define __scratch_x(group)
#define __scratch_y(group)
#define __isr
#define __force_inline inline __attribute__((always_inline))
#define __always_inline __attribute__((always_inline))
#define __noinline __attribute__((noinline))
#define __packed __attribute__((packed))
#define __aligned(n) __attribute__((aligned(n)))
#define __unused __attribute__((unused))
#define __used __attribute__((used))
#ifndef __weak
#define __weak __attribute__((weak))
#endif
#ifndef count_of
#define count_of(a) (sizeof(a) / sizeof((a)[0]))
#endif
#ifndef MIN
#define MIN(a, b) ((b) > (a) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif

#define __compiler_memory_barrier() __asm__ volatile ("" ::: "memory")
#define __dmb() __sync_synchronize()
#define __dsb() __sync_synchronize()
#define __isb() __sync_synchronize()
#define __mem_fence_acquire() __sync_synchronize()
#define __mem_fence_release() __sync_synchronize()

#define hard_assert(x) do { if (!(x)) sim_panic("hard_assert failed: %s", #x); } while (0)
#define invalid_params_if(x, test) do { if (test) sim_panic("invalid params: %s", #test); } while (0)
#define valid_params_if(x, test) do { if (!(test)) sim_panic("invalid params: !%s", #test); } while (0)

#ifdef __cplusplus
extern "C" {
#endif
void sim_panic(const char *fmt, ...) __attribute__((noreturn));
void panic(const char *fmt, ...) __attribute__((noreturn));
void sim_hw_access(void);                       /* see header comment */
void tight_loop_contents(void);                 /* services the simulator; busy loops call it */
uint get_core_num(void);
#ifdef __cplusplus
}
#endif

#define SIM_HW_ACCESS(block) (sim_hw_access(), (block))

#endif
