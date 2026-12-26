/* Stand-in for hardware/uart.h: UART0 is the debug console (stdout of the simulator, uart.log). */
#ifndef _HARDWARE_UART_H
#define _HARDWARE_UART_H

#include "pico.h"

typedef struct uart_inst { int index; bool enabled; uint32_t baud; } uart_inst_t;

#ifdef __cplusplus
extern "C" {
#endif
extern uart_inst_t sim_uart_inst[2];
uint uart_init(uart_inst_t *uart, uint baudrate);
void uart_deinit(uart_inst_t *uart);
bool uart_is_enabled(uart_inst_t *uart);
void uart_puts(uart_inst_t *uart, const char *s);
void uart_putc(uart_inst_t *uart, char c);
void uart_putc_raw(uart_inst_t *uart, char c);
void uart_write_blocking(uart_inst_t *uart, const uint8_t *src, size_t len);
bool uart_is_readable(uart_inst_t *uart);
char uart_getc(uart_inst_t *uart);
static inline uint uart_get_index(uart_inst_t *uart) { return (uint)uart->index; }
#ifdef __cplusplus
}
#endif
#define uart0 (&sim_uart_inst[0])
#define uart1 (&sim_uart_inst[1])
#define uart_default uart0
#endif
