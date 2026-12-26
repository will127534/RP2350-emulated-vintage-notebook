/* hostlink.cpp (Pi): the notebook's link to the ESP32 for pcbench: the firmware's own wifi_link.c, net.c and setup.c on a thread in core 0's place, their UART on a
 * TCP connection to fakeesp.py. Takes the place of ../../../pc/com_sock.c (`-com <port>'). Use pcbench with -rt. */
#include "pico_shim.h"
#include <thread>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
extern "C" void net_start(void);
extern "C" void net_poll(void);

uint64_t time_us_64(void)
{
	static struct timespec t0;
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	if (!t0.tv_sec) t0 = t;
	return (uint64_t)(t.tv_sec - t0.tv_sec) * 1000000 + (t.tv_nsec - t0.tv_nsec) / 1000;
}
uart_hw_t uart_regs;
void (*uart_irq)(void);
static int fd = -1;
static uint8_t in[32], out[512]; static int in_n, in_i, out_n;		/* the receive FIFO; what has been sent in this round */
reg_dr::operator uint32_t() { return in[in_i++]; }
void reg_dr::operator=(uint32_t v) { out[out_n++] = v; }
reg_fr::operator uint32_t() { return (in_i == in_n ? UART_UARTFR_RXFE_BITS : 0) | (out_n == sizeof out ? UART_UARTFR_TXFF_BITS : 0); }

static void core0(void)
{
	for (;;) {
		if (in_i == in_n) { in_i = 0; in_n = read(fd, in, sizeof in); if (in_n < 0) in_n = 0; }
		if ((in_i < in_n && uart_regs.imsc & UART_UARTIMSC_RXIM_BITS) || uart_regs.imsc & UART_UARTIMSC_TXIM_BITS) uart_irq();
		net_poll();
		for (int i = 0; i < out_n; ) { int k = write(fd, out + i, out_n - i); if (k > 0) i += k; else usleep(100); }
		memset(out, 0, sizeof out); out_n = 0;
		if (in_i == in_n) usleep(250);
	}
}
extern "C" int com_sock_open(int port)
{
	struct sockaddr_in a = {};
	int on = 1;
	a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { perror("com"); return 1; }
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
	fcntl(fd, F_SETFL, O_NONBLOCK);
	net_start();
	std::thread(core0).detach();
	return 0;
}
