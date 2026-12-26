/* bios14.h: INT 14h for COM1, part of bios.c. Times come from the machine's clock; a wait leaves the interrupts to the guest after a few characters' time */
#include "uart.h"

static struct { u8 on; u64 from; } C14;
static int com_wait(int mask)		/* DONE: LSR has one of the bits; DONE_C: time-out; else ask again */
{
	if (uart_read(5) & mask) { C14.on = 0; return DONE; }
	u64 t = now_us();
	if (!C14.on) { C14.on = 1; C14.from = t; }
	u32 e = (u32)(t - C14.from), lim = 1000000u * (bda[0x7c] ? bda[0x7c] : 1);
	if (e >= lim) {
		C14.on = 0;
		if (e < lim + 1000000) return DONE_C;
		C14.on = 1; C14.from = t;	/* the rest of a call that was broken off long ago */
	}
	if (e > 3000 && e > 3 * uart_byte_us()) return WAIT;
	B.touch = 0x400; B.touch_w = 0;
	return TOUCH;
}
static void com_format(int div, int lcr)
{
	uart_write(3, 0x80); uart_write(0, div); uart_write(1, div >> 8);
	uart_write(3, lcr); uart_write(1, 0);
}
static int int14(void)
{
	static const u16 div0[] = { 1047, 768, 384, 192, 96, 48, 24, 12, 6 }, par[] = { 0, 0x08, 0x18, 0x28, 0x38 };
	u8 al = AL_, st;
	int r;
	NEED_BDA();
	if (REG16(DX) || !uart_there() || !r16le(bda)) { set16(AX, 0x8000 | al); return DONE; }
	switch (AH_) {
	case 0: com_format(div0[al >> 5], al & 0x1f); break;
	case 1:
		uart_write(4, (uart_read(4) & 8) | 3);
		if ((r = com_wait(0x20)) < DONE) return r;
		if (r == DONE_C) { set_ah(0x80 | uart_read(5)); return DONE; }
		uart_write(0, al);
		set_ah(uart_read(5));
		return DONE;
	case 2:
		uart_write(4, (uart_read(4) & 8) | 3);
		if ((r = com_wait(1)) < DONE) return r;
		if (r == DONE_C) { set_ah(0x80 | uart_read(5)); return DONE; }
		st = uart_read(5) & 0x1e;
		set16(AX, st << 8 | uart_read(0));
		return DONE;
	case 3: break;
	case 4: {
		u8 bh = REG16(BX) >> 8, bl = REG16(BX), ch = REG16(CX) >> 8, cl = REG16(CX);
		if (bh > 4 || ch > 3 || cl > 8) { set16(AX, 0x8000 | al); return DONE; }
		com_format(div0[cl], ch | (bl ? 4 : 0) | par[bh] | (al ? 0x40 : 0));
		break; }
	case 5:
		if (al == 1) uart_write(4, REG16(BX));
		else set16(BX, (REG16(BX) & 0xff00) | uart_read(4));
		break;
	default: pc_log('b', 0x1400 | AH_, REG16(AX)); set16(AX, 0x8000 | al); return DONE;
	}
	set16(AX, uart_read(5) << 8 | uart_read(6));
	return DONE;
}
