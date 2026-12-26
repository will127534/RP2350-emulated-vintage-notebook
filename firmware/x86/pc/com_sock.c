/* com_sock.c: COM1 of pcbench on a TCP connection to a fake modem that listens on 127.0.0.1 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include "uart.h"

static int fd = -1;
static uint8_t b[4096]; static int n, i;
static unsigned look;
static int tx_room(void) { struct pollfd p = { fd, POLLOUT, 0 }; return poll(&p, 1, 0) == 1 && p.revents & POLLOUT; }
static void tx(uint8_t c) { if (write(fd, &c, 1) != 1) perror("com"); }
static int rx_avail(void)
{
	if (i < n) return 1;
	if (look++ & 7) return 0;		/* a system call at every eighth look */
	i = 0; n = read(fd, b, sizeof b);
	if (n < 0) n = 0;
	return n > 0;
}
static uint8_t rx(void) { return b[i++]; }
int com_sock_open(int port)
{
	static const pc_serial s = { tx_room, tx, rx_avail, rx };
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	int on = 1;
	fd = socket(AF_INET, SOCK_STREAM, 0);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { perror("com"); return 1; }
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
	fcntl(fd, F_SETFL, O_NONBLOCK);
	pc_com1(&s);
	return 0;
}
