/* machine.c : ports, interrupt controllers, timer, clock, DMA registers and the run loop of vnb386's PC */
#include "pc_int.h"
#if PC_SOUND
#include "snd.h"
#if PC_ADLIB
#include "adlib.h"
#endif
#endif
#ifdef PC_COM1
#include "uart.h"
#endif
#if PC_APM
#include "apm.h"
#endif

machine M;

/* ---- log of what is not there ---- */
#if PC_LOG_ENTRIES
static pc_log_entry logtab[PC_LOG_ENTRIES];
void pc_log(int kind, int key, int val)
{
	int i;
	for (i = 0; i < PC_LOG_ENTRIES && logtab[i].count; i++)
		if (logtab[i].kind == kind && logtab[i].key == (u16)key) { logtab[i].count++; logtab[i].val = val; return; }
	if (i == PC_LOG_ENTRIES) return;
	CPUI386_State s;
	cpui386_get_state(M.cpu, &s);
	logtab[i] = (pc_log_entry){ kind, key, val, s.seg[1], s.ip, 1 };
}
int pc_log_get(int i, pc_log_entry *e)
{
	if (i < 0 || i >= PC_LOG_ENTRIES || !logtab[i].count) return 0;
	*e = logtab[i];
	return 1;
}
#else
void pc_log(int kind, int key, int val) { (void)kind; (void)key; (void)val; }
int pc_log_get(int i, pc_log_entry *e) { (void)i; (void)e; return 0; }
#endif

/* ---- 8259 pair ---- */
/* highest-priority request of one controller that beats what is in service, or -1 */
static int pic_pick(pic_t *p)
{
	u8 req = p->irr & ~p->imr;
	if (!req) return -1;
	for (int i = 0; i < 8; i++) {
		int n = (p->prio + i) & 7;
		if (p->special ? ((p->isr & ~p->imr) >> n) & 1 : (p->isr >> n) & 1) {
			/* the slave's own nesting: IR2 in service does not block the slave's higher requests */
			if (!(p == &M.pic[0] && n == 2 && (req & 4) && p->need4 & 0x80)) return -1;
		}
		if ((req >> n) & 1) return n;
	}
	return -1;
}
static void pic_update(void)
{
	if (pic_pick(&M.pic[1]) >= 0) M.pic[0].irr |= 4; else M.pic[0].irr &= ~4;
	M.pic_out = pic_pick(&M.pic[0]) >= 0;
}
void pic_raise(int irq)
{
	M.pic[irq >> 3].irr |= 1 << (irq & 7);
	pic_update();
}
void pic_lower(int irq)
{
	M.pic[irq >> 3].irr &= ~(1 << (irq & 7));
	pic_update();
}
static int pic_ack(pic_t *p)
{
	int n = pic_pick(p);
	if (n < 0) return 7;
	p->irr &= ~(1 << n);
	if (p->autoeoi) { if (p->autoeoi & 2) p->prio = (n + 1) & 7; }
	else p->isr |= 1 << n;
	return n;
}
static int pic_read_irq(void *o)
{
	(void)o;
	int n = pic_ack(&M.pic[0]), v = M.pic[0].base + n;
	if (n == 2) v = M.pic[1].base + pic_ack(&M.pic[1]);
	M.n.irqs++;
#if PC_APM
	if (n) apm_other_irqs++;
#endif
	pic_update();
	return v;
}
static void pic_write(int port, u8 v)
{
	pic_t *p = &M.pic[port >> 7];
	if (port & 1) {
		switch (p->icw) {
		case 2: p->base = v & 0xf8; p->icw = (p->need4 & 2) ? ((p->need4 & 1) ? 4 : 0) : 3; return;
		case 3: p->icw = (p->need4 & 1) ? 4 : 0; return;
		case 4: p->autoeoi = (v >> 1) & 1; p->need4 = (p->need4 & 0x7f) | ((v & 0x10) << 3); p->icw = 0; return;
		}
		p->imr = v;
	} else if (v & 0x10) {
		p->irr = p->isr = p->imr = p->prio = p->autoeoi = p->special = p->readisr = p->poll = 0;
		p->icw = 2;
		p->need4 = v & 3;
	} else if (v & 8) {
		if (v & 4) p->poll = 1;
		if (v & 2) p->readisr = v & 1;
		if (v & 0x40) p->special = (v >> 5) & 1;
	} else {
		int n = v & 7;
		switch (v >> 5) {
		case 1: case 5:			/* EOI of the highest in service; 5 = and rotate */
			for (int i = 0; i < 8; i++) {
				n = (p->prio + i) & 7;
				if ((p->isr >> n) & 1) { p->isr &= ~(1 << n); if (v & 0x80) p->prio = (n + 1) & 7; break; }
			}
			break;
		case 3: p->isr &= ~(1 << n); break;
		case 7: p->isr &= ~(1 << n); p->prio = (n + 1) & 7; break;
		case 6: p->prio = (n + 1) & 7; break;
		case 4: p->autoeoi |= 2; break;
		case 0: p->autoeoi &= ~2; break;
		}
	}
	pic_update();
}
static u8 pic_read(int port)
{
	pic_t *p = &M.pic[port >> 7];
	if (p->poll) {
		p->poll = 0;
		int n = pic_pick(p);
		if (n < 0) return 7;
		pic_ack(p);
		pic_update();
		return 0x80 | n;
	}
	return port & 1 ? p->imr : p->readisr ? p->isr : p->irr;
}
void pic_unmask(int irq)
{
	M.pic[irq >> 3].imr &= ~(1 << (irq & 7));
	pic_update();
}
void pic_bios_setup(void)
{
	memset(M.pic, 0, sizeof M.pic);
	M.pic[0].base = 0x08; M.pic[0].imr = 0xb8;
	M.pic[1].base = 0x70; M.pic[1].imr = M.cfg.fpu ? 0xcf : 0xef;	/* IRQ 12 open, as after a real BIOS: Windows in enhanced mode keeps the
						 * mask it finds here, and does not see pic_unmask() of a later INT 15h/C200h */
	pic_update();
}

/* ---- 8254 ---- */
/* the timer's own clock, 1.193182 MHz, from the microseconds (no division) */
static u64 pit_clock(void)
{
	u64 t = now_us();
	u32 hi = t >> 32, lo = (u32)t;
	return t + (u64)hi * 829710372u + (((u64)lo * 829710372u) >> 32);
}
static u32 pit_elapsed(pit_ch *c, u64 t)
{
	if (!c->gate) return c->held;
	u64 e = t - c->start;
	if (e >> 32) {			/* long ago: move the start up by whole periods */
		if (c->mode == 2 || c->mode == 3) { c->start += e - e % c->n; e = t - c->start; }
		else { c->start = t - 0x7fffffff; e = 0x7fffffff; }
	}
	return (u32)e;
}
static int pit_out(pit_ch *c, u64 t)
{
	if (!c->n) return c->mode != 0;
	u32 e = pit_elapsed(c, t);
	switch (c->mode) {
	case 0: case 1: return e >= c->n;
	case 2: return e % c->n != c->n - 1;
	case 3: return e % c->n < (c->n + 1) / 2;
	default: return e != c->n;
	}
}
static u16 pit_count(pit_ch *c, u64 t)
{
	if (!c->n) return 0;
	u32 e = pit_elapsed(c, t), v;
	switch (c->mode) {
	case 2: v = c->n - e % c->n; break;
	case 3: v = c->n - ((2 * (e % c->n)) % c->n & ~1u); break;
	default: v = c->n - e;
	}
	if (c->bcd) { v %= 10000; v = v % 10 | (v / 10 % 10) << 4 | (v / 100 % 10) << 8 | v / 1000 << 12; }
	return v;
}
/* The time a reader of the counter sees. IRQ 0 is flagged between slices, up to 0.1 ms after the counter has started again; a program that puts its own
 * tick count and the counter together (Norton SI, profilers, many games) would find itself 55 ms in the past. So the counter stands at its end until the tick is taken. */
static u64 pit_seen(pit_ch *c)
{
	u64 t = pit_clock();
	if (c != &M.pit[0] || !M.irq0_on || (c->mode != 2 && c->mode != 3)) return t;
	if (!(M.pic[0].irr & 1)) return (int64_t)(t - M.irq0_at) >= 0 ? M.irq0_at - 1 : t;
	return t - c->start < 300 && c->n > 2000 ? c->start + c->n - 1 : t;	/* flagged a moment ago, not taken yet: the program has interrupts off while it reads */
}
static void pit_load(int i, u16 v)
{
	pit_ch *c = &M.pit[i];
	u64 t = pit_clock();
	if (c->bcd) v = (v & 15) + (v >> 4 & 15) * 10 + (v >> 8 & 15) * 100 + (v >> 12) * 1000;
	c->n = v ? v : c->bcd ? 10000 : 0x10000;
	if (c->n == 1 && (c->mode == 2 || c->mode == 3)) c->n = 2;
	c->start = t;
	c->held = 0;
	if (i == 0) { M.irq0_at = t + c->n; M.irq0_on = c->mode == 1 ? 0 : 1; }
}
static void pit_write(int port, u8 v)
{
	if (port == 0x43) {
		int ch = v >> 6;
		if (ch == 3) {			/* read-back */
			u64 t = pit_clock();
			for (int i = 0; i < 3; i++) {
				if (!(v & (2 << i))) continue;
				pit_ch *c = &M.pit[i];
				if (!(v & 0x10) && !c->status_latched) {
					c->status_latched = 1;
					c->status = pit_out(c, t) << 7 | (c->n ? 0 : 0x40) | c->rw << 4 | c->mode << 1 | c->bcd;
				}
				if (!(v & 0x20) && !c->latched) { c->latch = pit_count(c, pit_seen(c)); c->latched = c->rw; }
			}
			return;
		}
		pit_ch *c = &M.pit[ch];
		if (!(v & 0x30)) {
			if (!c->latched) { c->latch = pit_count(c, pit_seen(c)); c->latched = c->rw; }
			return;
		}
		c->rw = (v >> 4) & 3;
		c->mode = (v >> 1) & 7;
		if (c->mode > 5) c->mode &= 3;
		c->bcd = v & 1;
		c->n = 0;
		c->wsecond = c->rsecond = c->latched = c->status_latched = 0;
		if (ch == 0) M.irq0_on = 0;
		return;
	}
	pit_ch *c = &M.pit[port & 3];
	switch (c->rw) {
	case 1: pit_load(port & 3, v); break;
	case 2: pit_load(port & 3, v << 8); break;
	default:
		if (!c->wsecond) { c->wlow = v; c->wsecond = 1; }
		else { c->wsecond = 0; pit_load(port & 3, c->wlow | v << 8); }
	}
}
static u8 pit_read(int port)
{
	if (port == 0x43) return 0xff;
	pit_ch *c = &M.pit[port & 3];
	if (c->status_latched) { c->status_latched = 0; return c->status; }
	if (c->latched) {
		u8 v;
		if (c->latched == 3) { c->latched = 2; return c->latch; }
		v = c->rw == 1 ? c->latch : c->latch >> 8;
		c->latched = 0;
		return v;
	}
	u16 v = pit_count(c, pit_seen(c));
	if (c->rw == 1) return v;
	if (c->rw == 2) return v >> 8;
	c->rsecond ^= 1;
	return c->rsecond ? v : v >> 8;
}
static void pit_gate2(int on)
{
	pit_ch *c = &M.pit[2];
	if (on == c->gate) return;
	u64 t = pit_clock();
	if (!on) { c->held = pit_elapsed(c, t); c->gate = 0; }
	else { c->gate = 1; c->start = c->mode == 0 || c->mode == 4 ? t - c->held : t; }
}
/* IRQ 0 when its time has come. A tick that finds the last one still waiting stays due, so that none is lost, up to
 * half a second behind. What is owed after a long host call (video memory turned, a long disk transfer) comes one by one, at least half a period or 4 ms apart, never
 * in a burst: a handler that ends the interrupt first and works then (Doom's, at 140 Hz) would be entered again and again inside itself. Seen under
 * DOS/4GW: IRQ 0 stays in service for ever, no timer, no sound. A real PC has at most one waiting. */
static void pit_irq0(void)
{
	u64 t = pit_clock();
	if ((int64_t)(t - M.irq0_at) < 0 || (M.pic[0].irr & 1)) return;
	pit_ch *c = &M.pit[0];
	if (t - M.irq0_last < (c->n < 9544 ? c->n / 2 : 4772)) return;
	M.irq0_last = t;
	pic_raise(0);
	if (c->mode != 2 && c->mode != 3) { M.irq0_on = 0; return; }
	M.irq0_at += c->n;
	if ((int64_t)(t - M.irq0_at) > 600000) M.irq0_at = t + c->n;
	c->start = M.irq0_at - c->n;
}

/* After something that took long inside one instruction (a disk transfer): a tick that has come due is flagged now, so that the CPU takes it at the IRET of
 * the BIOS call. Three transfers of 64 KB in one slice of 512 instructions are 0.1 s, and only one of their two ticks would come */
void pc_catch_up(void)
{
	if (M.irq0_on) pit_irq0();
	if (M.pic_out) cpui386_raise_irq(M.cpu);
}
void io_bios_timer(void)
{
	pit_write(0x43, 0x36); pit_write(0x40, 0); pit_write(0x40, 0);
	pit_write(0x43, 0xb6); pit_write(0x42, 0x33); pit_write(0x42, 0x05);
}

/* ---- port 61h: speaker gate, refresh toggle ---- */
static u8 port61_read(void)
{
	u8 v = M.port61 & 0x0f;
	if ((now_us() >> 4) & 1) v |= 0x10;	/* memory refresh, about every 15 us */
	if (pit_out(&M.pit[2], pit_clock())) v |= 0x20;
	return v;
}

/* ---- clock and CMOS ---- */
static const u8 mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
void secs_to_date(u32 s, int *y, int *mo, int *d, int *h, int *mi, int *se, int *wd)
{
	*se = s % 60; s /= 60; *mi = s % 60; s /= 60; *h = s % 24; s /= 24;
	*wd = (s + 2) % 7;			/* 1 Jan 1980 was a Tuesday; 0 = Sunday */
	int yy = 1980, m = 0;
	for (;; yy++) { u32 n = yy % 4 == 0 && yy != 2100 ? 366 : 365; if (s < n) break; s -= n; }
	for (;; m++) { u32 n = mdays[m] + (m == 1 && yy % 4 == 0 && yy != 2100); if (s < n) break; s -= n; }
	*y = yy; *mo = m + 1; *d = s + 1;
}
u32 date_to_secs(int y, int mo, int d, int h, int mi, int se)
{
	u32 n = 0;
	if (y < 1980) y = 1980;
	if (mo < 1 || mo > 12) mo = 1;
	for (int i = 1980; i < y; i++) n += i % 4 == 0 && i != 2100 ? 366 : 365;
	for (int i = 0; i < mo - 1; i++) n += mdays[i] + (i == 1 && y % 4 == 0 && y != 2100);
	return (((n + d - 1) * 24 + h) * 60 + mi) * 60 + se;
}
u32 rtc_seconds(void) { return M.rtc_base + (u32)(now_us() / 1000000); }
void rtc_set_seconds(u32 s) { M.rtc_base = s - (u32)(now_us() / 1000000); }
static u8 rtc_fmt(int v) { return M.cmos[0x0b] & 4 ? v : v / 10 << 4 | v % 10; }
static int rtc_unfmt(u8 v) { return M.cmos[0x0b] & 4 ? v : (v >> 4) * 10 + (v & 15); }
static u8 cmos_read(void)
{
	int i = M.cmos_idx, y, mo, d, h, mi, s, wd;
	if (i < 10 || i == 0x32) {
		if (i == 1 || i == 3 || i == 5) return M.cmos[i];	/* alarm */
		if (M.cmos[0x0b] & 0x80) return M.cmos[i];		/* being set */
		secs_to_date(rtc_seconds(), &y, &mo, &d, &h, &mi, &s, &wd);
		switch (i) {
		case 0: return rtc_fmt(s);
		case 2: return rtc_fmt(mi);
		case 4:
			if (M.cmos[0x0b] & 2) return rtc_fmt(h);
			return rtc_fmt(h % 12 ? h % 12 : 12) | (h >= 12 ? 0x80 : 0);
		case 6: return rtc_fmt(wd + 1);
		case 7: return rtc_fmt(d);
		case 8: return rtc_fmt(mo);
		case 9: return rtc_fmt(y % 100);
		default: return y / 1000 << 4 | y / 100 % 10;
		}
	}
	if (i == 0x0a) return (M.cmos[i] & 0x7f) | ((u32)(now_us() % 1000000) >= 999756 ? 0x80 : 0);
	if (i == 0x0c) { u8 v = M.rtc_c; M.rtc_c = 0; pic_lower(8); return v; }
	if (i == 0x0d) return 0x80;
	return M.cmos[i];
}
static void cmos_commit(void)
{
	int h = M.cmos[4];
	if (M.cmos[0x0b] & 2) h = rtc_unfmt(h); else h = rtc_unfmt(h & 0x7f) % 12 + (h & 0x80 ? 12 : 0);
	int y = rtc_unfmt(M.cmos[9]);
	y += y < 80 ? 2000 : 1900;
	rtc_set_seconds(date_to_secs(y, rtc_unfmt(M.cmos[8]), rtc_unfmt(M.cmos[7]), h, rtc_unfmt(M.cmos[2]), rtc_unfmt(M.cmos[0])));
}
static void cmos_write(u8 v)
{
	int i = M.cmos_idx;
	if (i < 10) {
		if (i == 1 || i == 3 || i == 5) { M.cmos[i] = v; return; }
		if (!(M.cmos[0x0b] & 0x80)) {		/* set while running: take the others as they are */
			u8 keep = M.cmos_idx;
			for (int k = 0; k < 10; k++) if (k != 1 && k != 3 && k != 5) { M.cmos_idx = k; M.cmos[k] = cmos_read(); }
			M.cmos_idx = keep;
			M.cmos[i] = v;
			cmos_commit();
		} else M.cmos[i] = v;
		return;
	}
	if (i == 0x0c || i == 0x0d || i == 0x32) return;
	if (i == 0x0b) {
		u8 old = M.cmos[0x0b];
		if ((v & 0x80) && !(old & 0x80)) {
			u8 keep = M.cmos_idx;
			for (int k = 0; k < 10; k++) if (k != 1 && k != 3 && k != 5) { M.cmos_idx = k; M.cmos[k] = cmos_read(); }
			M.cmos_idx = keep;
		}
		M.cmos[0x0b] = v;
		if (!(v & 0x80) && (old & 0x80)) cmos_commit();
		M.rtc_next = now_us();
		return;
	}
	M.cmos[i] = v;
}
static u32 rtc_period(void)
{
	int r = M.cmos[0x0a] & 15;
	if (!(M.cmos[0x0b] & 0x40) || !r) return 1000000;
	if (r < 3) r += 7;
	return (1000000u << (r - 1)) >> 15;
}
static void rtc_poll(void)			/* only called with one of the three interrupts switched on */
{
	u64 t = now_us();
	if ((int64_t)(t - M.rtc_next) < 0) return;
	u32 per = rtc_period();
	M.rtc_next += per;
	if ((int64_t)(t - M.rtc_next) > 500000) M.rtc_next = t + per;
	u8 b = M.cmos[0x0b], c = 0;
	static u32 last;
	u32 s = rtc_seconds();
	if (b & 0x40) c |= 0x40;
	if (s != last) {
		last = s;
		c |= 0x10;
		int ss = s % 60, mi = s / 60 % 60, h = s / 3600 % 24;
		if ((M.cmos[1] >= 0xc0 || rtc_unfmt(M.cmos[1]) == ss) && (M.cmos[3] >= 0xc0 || rtc_unfmt(M.cmos[3]) == mi) &&
		    (M.cmos[5] >= 0xc0 || rtc_unfmt(M.cmos[5]) == h)) c |= 0x20;
	}
	M.rtc_c |= c;
	if (c & b & 0x70) { M.rtc_c |= 0x80; pic_raise(8); }
}

/* ---- DMA: registers that read back what was written, no transfers ---- */
static u8 dma_read(int c, int r)
{
#if PC_SOUND
	if (!c && r == 8) return snd_dma_status();
	if (!c && r < 8 && !M.dma_ff[c]) snd_dma_look(r);
#endif
	if (r >= 8) return 0;				/* status: nothing asked, nothing done */
	int f = M.dma_ff[c] ^= 1;
	return f ? M.dma[c][r] : M.dma[c][r] >> 8;
}
static void dma_write(int c, int r, u8 v)
{
#if PC_SOUND
	if (!c) snd_dma_look(r);
#endif
	if (r >= 8) {
		if (r == 12 || r == 13) M.dma_ff[c] = 0;
		else M.dma_reg[c][r - 8] = v;
	}
	else if (M.dma_ff[c] ^= 1) M.dma[c][r] = (M.dma[c][r] & 0xff00) | v;
	else M.dma[c][r] = (M.dma[c][r] & 0xff) | v << 8;
#if PC_SOUND
	if (!c) snd_dma(r, v);
#endif
}

/* ---- the coprocessor (pc_config.fpu; ../cpu/fpu387.inc) ----
 * As on an AT: an error raises IRQ 13 and holds the FPU's BUSY line until port F0h is written; F1h resets the FPU.
 * Weak, because tiny386's CPU and a core built without VNB386_FPU do not have them: then there is no coprocessor. */
extern void vnb386_fpu_irq(CPUI386 *cpu, void (*fn)(void *), void *ctx) __attribute__((weak));
extern void vnb386_fpu_ready(CPUI386 *cpu) __attribute__((weak));
extern void vnb386_fpu_reset(CPUI386 *cpu) __attribute__((weak));
extern const u32 *vnb386_fpu_ops(CPUI386 *cpu) __attribute__((weak));
struct pc_fpu pc_fpu_stat;
static void fpu_error(void *o) { (void)o; pc_fpu_stat.errors++; pic_raise(13); }
static void fpu_init(void)
{
	memset(&pc_fpu_stat, 0, sizeof pc_fpu_stat);
	if (!vnb386_fpu_irq) M.cfg.fpu = 0;
	if (!M.cfg.fpu) return;
	cpui386_enable_fpu(M.cpu);
	vnb386_fpu_irq(M.cpu, fpu_error, NULL);
	pc_fpu_stat.on = 1;
	pc_fpu_stat.ops = vnb386_fpu_ops(M.cpu);
}
static void fpu_port(int port)
{
	pic_lower(13);
	if (port & 1) vnb386_fpu_reset(M.cpu); else vnb386_fpu_ready(M.cpu);
}

/* ---- ports: a table of one byte for every 8 ports up to 3FFh ---- */
#if PC_SETUP
uint8_t setup_in(int port);		/* ../board/net/setup.h */
void setup_out(int port, uint8_t v);
#endif
enum { D_NONE, D_DMA1, D_PIC, D_PIT, D_KBC, D_CMOS, D_PAGE, D_92, D_BIOS, D_DMA2, D_VGA, D_QUIET, D_COM, D_SB, D_FPU, D_ADLIB, D_SETUP };
static const u8 devtab[128] = {
	[0x00] = D_DMA1, [0x01] = D_DMA1, [0x04] = D_PIC, [0x08] = D_PIT, [0x0c] = D_KBC, [0x0e] = D_CMOS,
	[0x10] = D_PAGE, [0x11] = D_PAGE, [0x12] = D_92, [0x14] = D_PIC, [PC_BIOS_PORT >> 3] = D_BIOS, [(PC_BIOS_PORT + PC_BIOS_PORTS - 1) >> 3] = D_BIOS,
	[0x18] = D_DMA2, [0x19] = D_DMA2, [0x1a] = D_DMA2, [0x1b] = D_DMA2,
#if PC_SETUP
	[0x1c] = D_SETUP,			/* E0h, E1h: the set-up program's way to the ESP32 (../board/net/setup.h) */
#endif
	[0x1d] = D_QUIET,			/* E8h-EFh: EDh is a delay port */
	[0x1e] = D_FPU,				/* F0h, F1h */
	[0x76] = D_VGA, [0x77] = D_VGA, [0x78] = D_VGA, [0x79] = D_VGA, [0x7a] = D_VGA, [0x7b] = D_VGA,
#if PC_SOUND
	[SB_PORT >> 3] = D_SB, [(SB_PORT >> 3) + 1] = D_SB,
#endif
#if PC_ADLIB
	[0x71] = D_ADLIB,			/* 388h, 389h; 228h and 229h come through sb_read, sb_write */
#endif
#ifdef PC_COM1
	[0x7f] = D_COM,
#endif
};
#ifdef PC_PORTSTAT			/* bench only: accesses of every port, [0] in, [1] out */
uint32_t pc_portstat[2][0x400];
#define PSTAT(d) pc_portstat[d][port & 0x3ff]++
#else
#define PSTAT(d)
#endif
static u8 io_read8(void *o, int port)
{
	(void)o;
	M.n.port_reads++;
	PSTAT(0);
	switch ((unsigned)port < 0x400 ? devtab[port >> 3] : D_NONE) {
	case D_VGA: return M.cfg.video.port_read(M.cfg.video.ctx, port);
	case D_PIC: if ((port & 0x7e) == 0x20) return pic_read(port); break;
	case D_PIT: if (port < 0x44) return pit_read(port); break;
	case D_KBC:
		if (port == 0x61) return port61_read();
		if (port == 0x60 || port == 0x64) return kbc_read(port);
		break;
	case D_CMOS: if (port == 0x71) return cmos_read(); if (port == 0x70) return 0xff; break;
	case D_PAGE: return port == 0x80 ? M.post_code : M.dma_page[port & 15];
#if PC_APM
	case D_92: if (port == 0x92) { apm_free_ports++; return M.port92; } break;
#else
	case D_92: if (port == 0x92) return M.port92; break;
#endif
	case D_DMA1: return dma_read(0, port & 15);
	case D_DMA2: return dma_read(1, (port >> 1) & 15);
	case D_QUIET: return 0xff;
#if PC_SOUND
	case D_SB: return sb_read(port);
#endif
#if PC_ADLIB
	case D_ADLIB: if (port < 0x38a) return adlib_read(port); break;
#endif
#ifdef PC_COM1
	case D_COM: return uart_read(port);
#endif
#if PC_SETUP
	case D_SETUP: if (port < 0xe2) return setup_in(port); break;
#endif
	}
	pc_log('r', port, 0xff);
	return 0xff;
}
static void io_write8(void *o, int port, u8 v)
{
	(void)o;
	M.n.port_writes++;
	PSTAT(1);
	switch ((unsigned)port < 0x400 ? devtab[port >> 3] : D_NONE) {
	case D_VGA: M.cfg.video.port_write(M.cfg.video.ctx, port, v); return;
	case D_BIOS: if ((unsigned)(port - PC_BIOS_PORT) < PC_BIOS_PORTS) { bios_out(port); return; }
#if PC_APM
		if (port == PC_APM_PORT) { apm_port(); return; }
#endif
		break;
	case D_PIC: if ((port & 0x7e) == 0x20) { pic_write(port, v); return; } break;
#if PC_SOUND
	case D_SB: sb_write(port, v); return;
#endif
#if PC_ADLIB
	case D_ADLIB: if (port < 0x38a) { adlib_write(port, v); return; } break;
#endif
	case D_PIT:
#if PC_SOUND
		if (snd_spk_on && (port == 0x42 || (port == 0x43 && v >> 6 == 2 && v & 0x30))) snd_sync();
#endif
		if (port < 0x44) { pit_write(port, v); return; } break;
	case D_KBC:
#if PC_SOUND
		if (port == 0x61) snd_port61(v);
#endif
		if (port == 0x61) { M.port61 = v & 0x0f; pit_gate2(v & 1); return; }
		if (port == 0x60 || port == 0x64) { kbc_write(port, v); return; }
		break;
	case D_CMOS: if (port == 0x70) { M.cmos_idx = v & 0x7f; return; } if (port == 0x71) { cmos_write(v); return; } break;
	case D_PAGE: if (port == 0x80) M.post_code = v; else M.dma_page[port & 15] = v; return;
	case D_92: if (port == 0x92) { if ((v & 1) && !(M.port92 & 1)) M.reset_req = 1; M.port92 = v & ~1; return; } break;
	case D_DMA1: dma_write(0, port & 15, v); return;
	case D_DMA2: dma_write(1, (port >> 1) & 15, v); return;
	case D_QUIET: return;
	case D_FPU: if (M.cfg.fpu && port < 0xf2) { fpu_port(port); return; } break;
#ifdef PC_COM1
	case D_COM: uart_write(port, v); return;
#endif
#if PC_SETUP
	case D_SETUP: if (port < 0xe2) { setup_out(port, v); return; } break;
#endif
	}
	pc_log('w', port, v);
}
static u16 io_read16(void *o, int port)
{
	if (port >= 0x400) { pc_log('r', port, 0xffff); return 0xffff; }
	if ((port == 0x1ce || port == 0x1cf) && M.cfg.video.vbe_read16) return M.cfg.video.vbe_read16(M.cfg.video.ctx, port);
	u16 v = io_read8(o, port);
	return v | io_read8(o, port + 1) << 8;
}
static void io_write16(void *o, int port, u16 v)
{
	if (port >= 0x400) { pc_log('w', port, v); return; }
	if ((port == 0x1ce || port == 0x1cf) && M.cfg.video.vbe_write16) { M.cfg.video.vbe_write16(M.cfg.video.ctx, port, v); return; }
	if (devtab[port >> 3] == D_VGA && M.cfg.video.port_write16) {
		M.n.port_writes++;
		PSTAT(1);
		M.cfg.video.port_write16(M.cfg.video.ctx, port, v);
		return;
	}
	io_write8(o, port, v);
	io_write8(o, port + 1, v >> 8);
}
static u32 io_read32(void *o, int port) { u32 v = io_read16(o, port); return v | (u32)io_read16(o, port + 2) << 16; }
static void io_write32(void *o, int port, u32 v) { io_write16(o, port, v); io_write16(o, port + 2, v >> 16); }

/* ---- the machine ---- */
void pc_reset(void)
{
	/* CMOS and the clock live through a reset; memory too (the BIOS looks at 0:472h and CMOS 0Fh) */
	pic_bios_setup();
	memset(M.pit, 0, sizeof M.pit);
	M.pit[0].gate = M.pit[1].gate = 1;
	for (int i = 0; i < 3; i++) M.pit[i].rw = 3;
	M.irq0_on = 0;
	M.port92 = 2; M.port61 = 0; M.rtc_c = 0;
	M.cmos[0x0a] = 0x26; M.cmos[0x0b] = 2;
	kbc_reset();
#if PC_SOUND
	snd_reset();
#endif
#if PC_ADLIB
	adlib_reset();
#endif
#ifdef PC_COM1
	uart_reset();
#endif
#if PC_APM
	apm_reset();
#endif
	bios_install();
	M.reset_req = 0;
	cpui386_reset(M.cpu);
}
static void cmos_fill(void)
{
	u32 ext = M.cfg.mem_size > 0x100000 ? (M.cfg.mem_size - 0x100000) >> 10 : 0, lo = ext > 0xfc00 ? 0xfc00 : ext, hi;
	u8 *c = M.cmos;
	hi = M.cfg.mem_size > 0x1000000 ? (M.cfg.mem_size - 0x1000000) >> 16 : 0;
	c[0x10] = (M.cfg.disk_sectors[PC_FD0] ? 0x40 : 0) | (M.cfg.disk_sectors[PC_FD1] ? 0x04 : 0);
	c[0x12] = (M.cfg.disk_sectors[PC_HD0] ? 0xf0 : 0) | (M.cfg.disk_sectors[PC_HD1] ? 0x0f : 0);
	c[0x19] = c[0x1a] = 47;
	c[0x14] = 0x24 | (M.cfg.fpu ? 2 : 0) | (M.cfg.disk_sectors[PC_FD0] ? 1 : 0) | (M.cfg.disk_sectors[PC_FD1] ? 0x40 : 0);
	c[0x15] = 0x80; c[0x16] = 0x02;
	c[0x17] = c[0x30] = lo; c[0x18] = c[0x31] = lo >> 8;
	c[0x34] = hi; c[0x35] = hi >> 8;
	u16 sum = 0;
	for (int i = 0x10; i < 0x2e; i++) sum += c[i];
	c[0x2e] = sum >> 8; c[0x2f] = sum;
}
/* ../cpu/vnb386_ext.h; weak, because tiny386's CPU does not have it */
extern void vnb386_direct(CPUI386 *cpu, u32 pa, u32 len, u8 *host) __attribute__((weak));
extern void vnb386_hole(CPUI386 *cpu, u32 pa, u32 len) __attribute__((weak));
extern void vnb386_win(CPUI386 *cpu, const void *w) __attribute__((weak));
#ifndef PC_HOLE			/* 1: from the end of the VGA BIOS to F0000 there is nothing, as in a PC without adapters: free for */
#define PC_HOLE 1		/* EMM386's and Windows' page frame and upper memory. 0: RAM that reads FFh, which they leave alone */
#endif
static void direct_map(void *cpu, uint32_t pa, uint32_t len, uint8_t *host) { vnb386_direct(cpu, pa, len, host); }
void pc_init(const pc_config *cfg)
{
	CPU_CB *cb = NULL;
	memset(&M, 0, sizeof M);
	M.cfg = *cfg;
	M.rtc_base = cfg->rtc_secs;
	M.cpu = cpui386_new(cfg->cpu_gen ? cfg->cpu_gen : 3, (char *)cfg->mem, cfg->mem_size, &cb);
	cb->pic = NULL; cb->pic_read_irq = pic_read_irq;
	cb->io = NULL;
	cb->io_read8 = io_read8; cb->io_write8 = io_write8;
	cb->io_read16 = io_read16; cb->io_write16 = io_write16;
	cb->io_read32 = io_read32; cb->io_write32 = io_write32;
	const video_if *v = &M.cfg.video;
	cb->iomem = v->ctx;
	cb->iomem_read8 = v->mem_read8; cb->iomem_write8 = v->mem_write8;
	cb->iomem_read16 = v->mem_read16; cb->iomem_write16 = v->mem_write16;
	cb->iomem_read32 = v->mem_read32; cb->iomem_write32 = v->mem_write32;
	cb->iomem_write_string = v->mem_write_string;
	if (v->set_direct && vnb386_direct) v->set_direct(v->ctx, direct_map, M.cpu);
	if (v->win && vnb386_win) vnb386_win(M.cpu, v->win);
#if PC_HOLE
	u32 free_at = 0xc0000 + ((M.cfg.vga_rom ? M.cfg.vga_rom_size + 4095 : 0) & ~4095u);
	if (vnb386_hole && M.cfg.mem_size >= 0x100000) vnb386_hole(M.cpu, free_at, 0xf0000 - free_at);
#endif
	fpu_init();
	cmos_fill();
	pc_reset();
}
uint32_t pc_run(int steps)
{
#if PC_APM
	if (apm_at_rest) apm_rest_end();
#endif
	if (M.reset_req) pc_reset();
	if (M.irq0_on) pit_irq0();
	kbc_poll();
#if PC_SOUND
	if (snd_busy) snd_poll();
#endif
#ifdef PC_COM1
	uart_poll();
#endif
	if (M.cmos[0x0b] & 0x70) rtc_poll();
	if (M.cfg.video.poll) M.cfg.video.poll(M.cfg.video.ctx, (uint32_t)now_us());
	/* Flagged also while IF = 0: the CPU then ends its slice at the STI, POPF or IRET that opens the door. The price: a
	 * request that is masked or read away before that is delivered as a false IRQ 7, as a slow real 8259 would. */
	if (M.pic_out) cpui386_raise_irq(M.cpu);
	long c = cpui386_get_cycle(M.cpu);
#if PC_APM
	if (!apm_pausing || !apm_resting())
#endif
	cpui386_step(M.cpu, steps);
	if (cpui386_get_cycle(M.cpu) != c || M.reset_req) return 0;
#if PC_APM
	apm_rest_begin();			/* until the next call */
#endif
	if (M.pic_out) return cpu_getflags(M.cpu) & 0x200 ? 0 : 1000;	/* HLT with interrupts off: only a reset helps */
	/* HLT, and nothing waiting: how long until the machine has something to do */
	if (kbc_waiting()) return 100;
	u32 w = 10000;
#if PC_APM
	if (apm_pausing) w = apm_nap_left();
#endif
	if (M.irq0_on) {
		int64_t d = (int64_t)(M.irq0_at - pit_clock());
		u32 us = d <= 0 ? 1 : d > 11000 ? 10000 : (u32)d - ((u32)d * 41 >> 8) + 1;	/* a little early never matters */
		if (us < w) w = us;
	}
#ifdef PC_COM1
	{ u32 c1 = uart_next(); if (c1 < w) w = c1; }
#endif
	if ((M.cmos[0x0b] & 0x70) && w > 200) w = 200;
#if PC_SOUND
	if (snd_busy && w > 400) w = 400;
#endif
	return w;
}
long pc_cycles(void) { return cpui386_get_cycle(M.cpu); }
const pc_counters *pc_get_counters(void) { return &M.n; }
struct CPUI386 *pc_cpu(void) { return M.cpu; }
