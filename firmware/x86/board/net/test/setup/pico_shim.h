/* pico_shim.h: as much of the Pico SDK as wifi_link.c, net.c and setup.c use, for a Linux thread that plays core 0. The UART's registers are objects: reading and writing
 * them moves bytes from and to a socket (hostlink.cpp). Compiled as C++ for that reason only. */
#pragma once
#include <stdint.h>
#include <string.h>
#include <stdbool.h>
#include <atomic>
#define __not_in_flash_func(f) f
static inline void __dmb(void) { std::atomic_thread_fence(std::memory_order_seq_cst); }
uint64_t time_us_64(void);
static inline uint32_t time_us_32(void) { return (uint32_t)time_us_64(); }
static inline uint32_t save_and_disable_interrupts(void) { return 0; }	/* the "interrupt" runs in the same thread, between two calls */
static inline void restore_interrupts(uint32_t) {}
struct reg_dr { void operator=(uint32_t v); operator uint32_t(); };
struct reg_fr { operator uint32_t(); };
struct uart_hw_t { reg_dr dr; reg_fr fr; uint32_t imsc, icr; };
extern uart_hw_t uart_regs;
#define uart1 0
#define UART1_IRQ 0
#define uart_get_hw(u) (&uart_regs)
enum { UART_UARTFR_TXFF_BITS = 0x20, UART_UARTFR_RXFE_BITS = 0x10, UART_UARTIMSC_TXIM_BITS = 0x20, UART_UARTIMSC_RXIM_BITS = 0x10, UART_UARTIMSC_RTIM_BITS = 0x40,
	UART_UARTICR_TXIC_BITS = 1, UART_UARTICR_RTIC_BITS = 2, UART_UARTICR_OEIC_BITS = 4, UART_UARTICR_FEIC_BITS = 8, UART_UARTICR_BEIC_BITS = 16 };
static inline void hw_set_bits(uint32_t *r, uint32_t b) { *r |= b; }
static inline void hw_clear_bits(uint32_t *r, uint32_t b) { *r &= ~b; }
extern void (*uart_irq)(void);
#define irq_set_exclusive_handler(n, f) (uart_irq = (f))
#define irq_set_enabled(n, b) ((void)0)
#define gpio_put(p, v) ((void)0)
#define gpio_set_function(p, f) ((void)0)
#define gpio_pull_up(p) ((void)0)
#define gpio_pull_down(p) ((void)0)
#define uart_init(u, b) ((void)0)
#define uart_set_format(u, d, s, p) ((void)0)
#define uart_set_hw_flow(u, a, b) ((void)0)
#define uart_set_fifo_enabled(u, b) ((void)0)
#define busy_wait_ms(n) ((void)0)
