/* kbc.c : 8042 keyboard controller with a keyboard (scan code set 1 from the front-end) and a PS/2 mouse */
#include "pc_int.h"

#define BYTE_US 250			/* between the reading of one byte and the arrival of the next from a device: a handler
					 * that reads port 60h twice must get the same byte (real ones take about 1 ms) */
static struct {
	u8 cmd;				/* command byte: 1 IRQ 1, 2 IRQ 12, 4 system, 10h keyboard off, 20h mouse off, 40h translation */
	u8 wait;			/* command that waits for its data byte at port 60h */
	u8 data, obf;			/* output buffer; 1 from keyboard or controller, 2 from mouse */
	u8 lastcmd, outport;
	u8 cq[4], cqaux, cqn;		/* the controller's own answers */
	u8 kq[32], kh, kn, kcmd, kscan, leds;
	u8 mq[16], mh, mn, mcmd, mon, mbut, mbut_sent, mres, mrate, mscale, mremote, mwrap;
	int mdx, mdy;
	u8 rep_sc, rep_ext, rep_rate, rep_delay;
	u64 next, rep_at, mnext;
} K;

static void kq(u8 v) { if (K.kn < sizeof K.kq) K.kq[(K.kh + K.kn++) & (sizeof K.kq - 1)] = v; }
static void mq(u8 v) { if (K.mn < sizeof K.mq) K.mq[(K.mh + K.mn++) & (sizeof K.mq - 1)] = v; }
static void cq(u8 v, int aux) { if (K.cqn < 4) { K.cq[K.cqn] = v; K.cqaux = (K.cqaux & ~(1 << K.cqn)) | aux << K.cqn; K.cqn++; } }

static void load(void)
{
	if (K.obf) return;
	if (K.cqn) {
		K.data = K.cq[0]; K.obf = K.cqaux & 1 ? 2 : 1;
		K.cqn--; K.cqaux >>= 1; K.cq[0] = K.cq[1]; K.cq[1] = K.cq[2]; K.cq[2] = K.cq[3];
	} else {
		if (!(K.kn && !(K.cmd & 0x10)) && !(K.mn && !(K.cmd & 0x20))) return;
		if ((int64_t)(now_us() - K.next) < 0) return;
		if (K.kn && !(K.cmd & 0x10)) { K.data = K.kq[K.kh]; K.kh = (K.kh + 1) & (sizeof K.kq - 1); K.kn--; K.obf = 1; }
		else { K.data = K.mq[K.mh]; K.mh = (K.mh + 1) & (sizeof K.mq - 1); K.mn--; K.obf = 2; }
	}
	if (K.obf == 1) { if (K.cmd & 1) pic_raise(1); }
	else if (K.cmd & 2) pic_raise(12);
}
static void mouse_defaults(void) { K.mrate = 100; K.mres = 2; K.mscale = K.mon = K.mremote = K.mwrap = K.mcmd = 0; K.mdx = K.mdy = 0; }
void mouse_reset(void) { mouse_defaults(); K.mn = 0; }
void kbc_reset(void)
{
	memset(&K, 0, sizeof K);
	K.outport = 3; K.kscan = 1; K.rep_rate = 0x0b; K.rep_delay = 1; K.cmd = 0x45;
	mouse_defaults();
}
/* The BIOS has just set the interrupt controller up, which forgets what was waiting there. A byte from a key pressed before that would lie in the output buffer
 * for ever, its interrupt lost, and no later key would get through: so what came before this moment is dropped, as a real BIOS empties the controller. */
void kbc_bios_enable(void) { K.cmd = 0x65; K.obf = 0; K.kn = 0; K.cqn = 0; K.rep_sc = 0; }
void mouse_bios(int on)
{
	K.mon = on;
	if (on) { K.cmd = (K.cmd | 2) & ~0x20; K.mdx = K.mdy = 0; K.mbut_sent = K.mbut; pic_unmask(2); pic_unmask(12); }
	else K.cmd = (K.cmd | 0x20) & ~2;
}
void mouse_set(int what, int val) { if (what == 0) K.mrate = val; else if (what == 1) K.mres = val; else K.mscale = val; }
int mouse_status(int i)
{
	return i == 1 ? K.mres : i == 2 ? K.mrate :
		(K.mremote << 6) | (K.mon << 5) | (K.mscale << 4) | (K.mbut & 1) << 2 | (K.mbut & 4) >> 1 | (K.mbut & 2) >> 1;
}
static int clamp(int v) { return v > 255 ? 255 : v < -255 ? -255 : v; }
static void mouse_packet(void)
{
	int dx = clamp(K.mdx), dy = clamp(K.mdy);
	K.mdx -= dx; K.mdy -= dy;
	dy = -dy;
	mq(8 | (K.mbut & 7) | (dx < 0 ? 0x10 : 0) | (dy < 0 ? 0x20 : 0));
	mq(dx); mq(dy);
	K.mbut_sent = K.mbut;
}
static void kbd_write(u8 v)			/* a byte for the keyboard */
{
	if (K.kcmd) {
		u8 c = K.kcmd;
		K.kcmd = 0;
		kq(0xfa);
		if (c == 0xed) K.leds = v;
		else if (c == 0xf3) { K.rep_rate = v & 0x1f; K.rep_delay = v >> 5 & 3; }
		else if (c == 0xf0) { if (!v) kq(0x41); else if (v != 2) pc_log('k', 0xf000 | v, v); }	/* set 2, as translation shows it */
		return;
	}
	switch (v) {
	case 0xed: case 0xf0: case 0xf3: K.kcmd = v; kq(0xfa); break;
	case 0xee: kq(0xee); break;
	case 0xf2: kq(0xfa); kq(0xab); kq(K.cmd & 0x40 ? 0x41 : 0x83); break;
	case 0xf4: K.kn = 0; K.kscan = 1; kq(0xfa); break;
	case 0xf5: K.kn = 0; K.kscan = 0; kq(0xfa); break;
	case 0xf6: K.kn = 0; K.kscan = 1; K.rep_rate = 0x0b; K.rep_delay = 1; kq(0xfa); break;
	case 0xff: K.kn = 0; K.kscan = 1; K.leds = 0; kq(0xfa); kq(0xaa); break;
	default: pc_log('k', 0x6000 | v, v); kq(0xfe);
	}
}
static void mouse_write(u8 v)			/* a byte for the mouse */
{
	if (K.mcmd) {
		if (K.mcmd == 0xf3) K.mrate = v; else K.mres = v & 3;
		K.mcmd = 0;
		mq(0xfa);
		return;
	}
	if (K.mwrap && v != 0xff && v != 0xec) { mq(v); return; }
	K.mn = 0;
	mq(0xfa);
	switch (v) {
	case 0xe6: K.mscale = 0; break;
	case 0xe7: K.mscale = 1; break;
	case 0xe8: case 0xf3: K.mcmd = v; break;
	case 0xe9: mq(mouse_status(0)); mq(K.mres); mq(K.mrate); break;
	case 0xea: K.mremote = 0; break;
	case 0xeb: mouse_packet(); break;
	case 0xec: K.mwrap = 0; break;
	case 0xee: K.mwrap = 1; break;
	case 0xf0: K.mremote = 1; break;
	case 0xf2: mq(0); break;
	case 0xf4: K.mon = 1; K.mdx = K.mdy = 0; break;
	case 0xf5: K.mon = 0; break;
	case 0xf6: mouse_defaults(); break;
	case 0xff: mouse_defaults(); mq(0xaa); mq(0x00); break;
	default: K.mn = 0; mq(0xfe); pc_log('m', v, v);
	}
}
u8 kbc_read(int port)
{
	load();
	if (port == 0x64)
		return (K.obf ? 1 : 0) | (K.obf == 2 ? 0x20 : 0) | (K.cmd & 4) | K.lastcmd << 3 | 0x10;
	u8 v = K.data;
	if (K.obf) {
		pic_lower(K.obf == 2 ? 12 : 1);
		K.obf = 0;
		K.next = now_us() + BYTE_US;
		if (K.cqn) load();
	}
	return v;
}
void kbc_write(int port, u8 v)
{
	if (port == 0x60) {
		u8 c = K.wait;
		K.lastcmd = 0; K.wait = 0;
		switch (c) {
		case 0: K.cmd &= ~0x10; kbd_write(v); break;
		case 0x60:
			if ((K.cmd & 0x40) && !(v & 0x40)) pc_log('k', 0x6060, v);	/* translation off: codes stay set 1 */
			K.cmd = v; break;
		case 0xd1: if (!(v & 1)) M.reset_req = 1; K.outport = v; M.port92 = (M.port92 & ~2) | (v & 2); break;
		case 0xd2: cq(v, 0); break;
		case 0xd3: cq(v, 1); break;
		case 0xd4: mouse_write(v); break;
		}
		load();
		return;
	}
	K.lastcmd = 1; K.wait = 0;
	switch (v) {
	case 0x20: cq(K.cmd, 0); break;
	case 0x60: case 0xd1: case 0xd2: case 0xd3: case 0xd4: K.wait = v; break;
	case 0xa7: K.cmd |= 0x20; break;
	case 0xa8: K.cmd &= ~0x20; break;
	case 0xa9: case 0xab: cq(0, 0); break;
	case 0xaa: K.cqn = 0; K.obf = 0; K.cmd |= 4; cq(0x55, 0); break;
	case 0xad: K.cmd |= 0x10; break;
	case 0xae: K.cmd &= ~0x10; break;
	case 0xc0: cq(0x80, 0); break;		/* not locked */
	case 0xd0: cq((K.outport & ~0x32) | (M.port92 & 2) | (K.obf == 1 ? 0x10 : 0) | (K.obf == 2 ? 0x20 : 0) | 1, 0); break;
	case 0xdd: M.port92 &= ~2; break;
	case 0xdf: M.port92 |= 2; break;
	case 0xfe: M.reset_req = 1; break;
	default:
		if (v >= 0xf0) { if (!(v & 1)) M.reset_req = 1; }	/* pulse the output port; FFh does nothing */
		else pc_log('k', 0x6400 | v, v);
	}
	load();
}
int kbc_waiting(void) { return !K.obf && (K.cqn || (K.kn && !(K.cmd & 0x10)) || (K.mn && !(K.cmd & 0x20))); }
static void key_code(int sc, int down) { if (K.rep_ext) kq(0xe0); kq(sc | (down ? 0 : 0x80)); }
void kbc_poll(void)
{
	if (K.rep_sc && (int64_t)(now_us() - K.rep_at) >= 0) {
		if (K.kn < 4) key_code(K.rep_sc, 1);
		u32 per = (8 + (K.rep_rate & 7)) * (4170u << (K.rep_rate >> 3));	/* the keyboard's own formula */
		K.rep_at = now_us() + per;
	}
	if (K.mon && !K.mn && !K.mremote && (K.mdx || K.mdy || K.mbut != K.mbut_sent) && (int64_t)(now_us() - K.mnext) >= 0) {
		mouse_packet();
		K.mnext = now_us() + (K.mrate >= 100 ? 10000 : 1000000 / (K.mrate ? K.mrate : 1));
	}
	if (!K.obf && (K.kn | K.mn | K.cqn)) load();
}
void pc_key(int sc, int down)
{
	if (!K.kscan) return;
	if (sc == 0xe1) {			/* Pause: make and break at once */
		static const u8 p[6] = { 0xe1, 0x1d, 0x45, 0xe1, 0x9d, 0xc5 };
		if (down && K.kn < 24) for (int i = 0; i < 6; i++) kq(p[i]);
		return;
	}
	if (K.kn > 24) return;
	K.rep_ext = sc > 0xff;
	key_code(sc & 0x7f, down);
	if (down) { K.rep_sc = sc & 0x7f; K.rep_at = now_us() + (K.rep_delay + 1) * 250000; }
	else K.rep_sc = 0;
}
void pc_mouse(int dx, int dy, int buttons)
{
	K.mbut = buttons & 7;
	if (K.mon || K.mremote) { K.mdx += dx; K.mdy += dy; }
}
int pc_leds(void) { return K.leds & 7; }
void kbc_leds(int l) { K.leds = l; }		/* the BIOS changed a lock state by itself */
int pc_key_room(void) { return K.kn < 4; }
/* A byte that comes while IRQ 12 is masked is never read and blocks the controller: Windows has the mouse switched on for a second before its
 * driver takes the interrupt, and then does not find the mouse. So nothing is given before somebody listens. */
int pc_mouse_ready(void) { return !K.mon || !(K.cmd & 2) || (K.cmd & 0x20) || (M.pic[1].imr & 0x10) || (M.pic[0].imr & 4) ? -1 : !K.mn && !K.mdx && !K.mdy && K.mbut == K.mbut_sent; }
uint32_t kbc_state_bytes(void) { return sizeof K; }
