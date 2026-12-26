/* uart.h: COM1 of vnb386's PC: a 16550A at 3F8h, IRQ 4 (uart.c), only in builds with PC_COM1. What hangs on it is given by the front-end. */
#ifndef VNB_UART_H
#define VNB_UART_H
#include <stdint.h>
typedef struct {			/* all called on the machine's core, must not wait */
	int (*tx_room)(void);		/* 1 = a byte can go out now */
	void (*tx)(uint8_t c);
	int (*rx_avail)(void);		/* 1 = a byte is there */
	uint8_t (*rx)(void);
} pc_serial;
/* before pc_init; NULL (as at the start): no serial port in this PC */
void pc_com1(const pc_serial *line);

typedef struct {
	uint32_t rx, tx;		/* bytes the guest has read, and has sent */
	uint32_t irqs;			/* rising edges of IRQ 4 */
	uint32_t breaks, rx_lost;	/* breaks sent (they go nowhere); bytes thrown away by the guest's own FIFO reset */
	uint32_t baud, lcr, mcr, ier, fcr;	/* as the guest has set them */
} pc_com_stat;
extern pc_com_stat pc_com1_stat;

/* machine.c and bios.c */
uint8_t uart_read(int port);
void uart_write(int port, uint8_t v);
void uart_reset(void);
void uart_poll(void);			/* every slice */
uint32_t uart_next(void);		/* microseconds until something is due, at most 10000 */
int uart_there(void);
uint32_t uart_byte_us(void);		/* how long one character takes on the line */
#endif
