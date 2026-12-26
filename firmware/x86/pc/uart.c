/* uart.c: COM1, a 16550A (uart.h).
 *
 * The line runs at the speed the guest sets: a character arrives, and leaves, no faster than its bits would. That is not for show: a serial
 * chip that gives the interrupt routine the next byte the moment it has read one keeps it inside for ever, and the program behind it never
 * empties its buffer (the Mac firmware lost every second PPP frame that way).
 * Nothing is ever lost for want of reading: when the FIFO is full, or the guest takes RTS back, the next byte waits outside (as with a modem that
 * minds RTS/CTS). A guest that has never raised RTS is given its bytes all the same.
 * The modem's lines CTS, DSR and DCD are always on: the link has no wires for them. */
#include "pc_int.h"
#include "uart.h"

pc_com_stat pc_com1_stat;
#define N pc_com1_stat
static const pc_serial *line;

enum { IER, FCR, LCR, MCR, LSR, MSR, SCR };
static struct {
	u8 ier, fcr, lcr, mcr, scr, err, delta;
	u8 rx[16], rh, rn, tx[16], th, tn;
	u8 thre, tmo, up;		/* "transmitter empty" and "characters are waiting" not yet told; the interrupt line */
	u8 last, full, rts_used;	/* a byte had to wait outside; the guest works with RTS */
	u16 div;
	u32 ct;				/* one character, in 1/16 us */
	u64 rx_at, tx_at, act;		/* 1/16 us: next character can be in; the shift register is free; last thing done to the receive FIFO */
} U;

static inline u64 now16(void) { return now_us() << 4; }
static int depth(void) { return U.fcr & 1 ? 16 : 1; }
static int trigger(void) { static const u8 t[4] = { 1, 4, 8, 14 }; return U.fcr & 1 ? t[U.fcr >> 6] : 1; }
static u8 bits(void) { return 0xff >> (3 - (U.lcr & 3)); }

static void timing(void)
{
	u32 b2 = 2 * (1 + 5 + (U.lcr & 3) + (U.lcr >> 3 & 1)) + (U.lcr & 4 ? U.lcr & 3 ? 4 : 3 : 2);	/* half bits: start, data, parity, stop */
	u32 d = U.div ? U.div : 0x10000;
	U.ct = (b2 * d * 1111 + 8) >> 4;	/* one bit = d * 8.6806 us */
	N.baud = 115200 / d; N.lcr = U.lcr;
}
static u8 modem_lines(void)
{
	if (U.mcr & 0x10) return (U.mcr & 1) << 5 | (U.mcr & 2) << 3 | (U.mcr & 4) << 4 | (U.mcr & 8) << 4;	/* loop: DTR RTS OUT1 OUT2 -> DSR CTS RI DCD */
	return 0xb0;
}
static int source(void)			/* what IIR says, 1 = nothing */
{
	if (U.ier & 4 && U.err) return 6;
	if (U.ier & 1) {
		if (U.rn >= trigger()) return 4;
		if (U.tmo) return 0x0c;
	}
	if (U.ier & 2 && U.thre) return 2;
	if (U.ier & 8 && U.delta) return 0;
	return 1;
}
static void update(void)
{
	int on = source() != 1 && (U.mcr & 0x18) == 8;	/* OUT2 opens the way to the bus; a loop inside the chip takes it off */
	if (on == U.up) return;
	U.up = on;
	if (on) { N.irqs++; pic_raise(4); } else pic_lower(4);
}
static void rx_put(u8 c, u64 t)
{
	U.rx[(U.rh + U.rn++) & 15] = c;
	U.act = t; U.tmo = 0;
}
static void run(void)			/* everything the time has brought since the last look */
{
	u64 t = now16();
	while (U.tn && t >= U.tx_at) {
		u8 c = U.tx[U.th];
		if (U.mcr & 0x10) { if (U.rn < depth()) rx_put(c, t); else U.err |= 2; }
		else { if (!line->tx_room()) break; line->tx(c); N.tx++; }
		U.th = (U.th + 1) & 15;
		if (!--U.tn) U.thre = 1;
		U.tx_at = t - U.tx_at < 16ull * U.ct ? U.tx_at + U.ct : t + U.ct;
	}
	if (!(U.mcr & 0x10) && (U.mcr & 2 || !U.rts_used))
		while (t >= U.rx_at && line->rx_avail()) {
			if (U.rn >= depth()) { U.full = 1; break; }
			rx_put(line->rx() & bits(), t);
			U.rx_at = t - U.rx_at < 16ull * U.ct ? U.rx_at + U.ct : t + U.ct;
		}
	if (U.fcr & 1 && U.rn && !U.tmo && t - U.act >= 4ull * U.ct) U.tmo = 1;
	update();
}

int uart_there(void) { return line != NULL; }
uint32_t uart_byte_us(void) { return (U.ct >> 4) + 1; }
void pc_com1(const pc_serial *l) { line = l; }
void uart_reset(void)
{
	u16 d = U.div;
	memset(&U, 0, sizeof U);
	U.div = d ? d : 12;
	U.thre = 0;
	timing();
	N.mcr = N.ier = N.fcr = 0;
}
void uart_poll(void)
{
	if (line && (U.tn | U.rn || line->rx_avail())) run();
}
uint32_t uart_next(void)
{
	if (!line) return 10000;
	u64 t = now16(), e = t + 160000;
	if (U.tn && U.tx_at < e) e = U.tx_at;
	if (U.fcr & 1 && U.rn && !U.tmo && U.act + 4ull * U.ct < e) e = U.act + 4ull * U.ct;
	if (U.rn < depth() && U.rx_at < e && line->rx_avail()) e = U.rx_at;
	return e <= t ? 1 : (u32)(e - t + 15) >> 4;
}
uint8_t uart_read(int port)
{
	u8 v;
	if (!line) return 0xff;
	int r = port & 7;
	if (U.lcr & 0x80 && r < 2) return r ? U.div >> 8 : U.div;
	run();
	switch (r) {
	case 0:
		if (U.rn) {			/* an empty one gives the last character again */
			U.last = U.rx[U.rh];
			U.rh = (U.rh + 1) & 15; U.rn--; N.rx++;
			U.act = now16(); U.tmo = 0;
			if (U.full) { U.full = 0; U.rx_at = U.act + U.ct; }	/* the one that waited takes its time to come in */
			update();
		}
		return U.last;
	case 1: return U.ier;
	case 2:
		v = source();
		if (v == 2) { U.thre = 0; update(); }
		return v | (U.fcr & 1 ? 0xc0 : 0);
	case 3: return U.lcr;
	case 4: return U.mcr;
	case 5:
		v = U.err | (U.rn ? 1 : 0) | (U.tn ? 0 : 0x20 | (now16() >= U.tx_at ? 0x40 : 0));
		U.err = 0;
		update();
		return v;
	case 6:
		v = modem_lines() | U.delta;
		U.delta = 0;
		update();
		return v;
	}
	return U.scr;
}
#ifdef PC_PORTSTAT		/* bench only */
#include <stdio.h>
void uart_show(char *s)
{
	sprintf(s, "ok read %u, sent %u, irqs %u, lost %u, breaks %u; %u baud, IER %02x FCR %02x LCR %02x MCR %02x, IIR %02x, receive FIFO %u, send %u, line %u, tmo %u, waiting outside %d; "
		"8259: irr %02x isr %02x imr %02x, up %u\n", N.rx, N.tx, N.irqs, N.rx_lost, N.breaks, N.baud, U.ier, U.fcr, U.lcr, U.mcr, source(), U.rn, U.tn, U.up, U.tmo,
		line ? line->rx_avail() : 0, M.pic[0].irr, M.pic[0].isr, M.pic[0].imr, M.pic_out);
}
#endif
void uart_write(int port, uint8_t v)
{
	if (!line) return;
	int r = port & 7;
	if (U.lcr & 0x80 && r < 2) {
		U.div = r ? (U.div & 0xff) | v << 8 : (U.div & 0xff00) | v;
		timing();
		return;
	}
	run();
	switch (r) {
	case 0:
		if (U.tn >= depth()) break;	/* written without looking: lost, as on the real one */
		if (!U.tn && now16() > U.tx_at) U.tx_at = now16();
		U.tx[(U.th + U.tn++) & 15] = v & bits();
		U.thre = 0;
		run();
		break;
	case 1:
		if (v & 2 && !(U.ier & 2) && !U.tn) U.thre = 1;
		N.ier = U.ier = v & 15;
		break;
	case 2:
		if ((v ^ U.fcr) & 1) v |= 6;	/* switching the FIFOs empties them */
		if (v & 2) { N.rx_lost += U.rn; U.rn = 0; U.tmo = 0; }
		if (v & 4) { if (U.tn) U.thre = 1; U.tn = 0; }
		N.fcr = U.fcr = v & 1 ? v & 0xc9 : 0;
		break;
	case 3:
		if (v & 0x40 && !(U.lcr & 0x40)) {
			N.breaks++;
			if (U.mcr & 0x10) { U.err |= 0x10; if (U.rn < depth()) rx_put(0, now16()); }
		}
		U.lcr = v;
		timing();
		break;
	case 4: {
		u8 a = modem_lines();
		N.mcr = U.mcr = v & 0x1f;
		if (v & 2 && !(v & 0x10)) U.rts_used = 1;
		u8 b = modem_lines(), d = a ^ b;
		U.delta |= (d >> 4 & 0x0b) | (a & ~b & 0x40 ? 4 : 0);
		break; }
	case 7: U.scr = v;
	}
	update();
}
