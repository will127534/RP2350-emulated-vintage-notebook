/* snd.c : see snd.h. Time is the timer's clock (1.193182 MHz) with 16 more bits behind the point. */
#include "pc_int.h"
#include "snd.h"
#if PC_ADLIB
#include "adlib.h"
#endif

#ifndef SND_HOT				/* the board puts what runs for every sample into on-chip RAM, the rest stays in flash */
#define SND_HOT
#endif

struct snd_ring snd_ring;
struct snd_stat snd_stat;
uint8_t snd_busy, snd_spk_on;

/* Levels: the speaker swings by SPK, the Sound Blaster's full scale is +/- 128 * SB_GAIN. Together at their loudest 6500 + 19200, below the
 * 28000 of the Mac firmware's start tones, which these speakers were tried with; a line that jumps after long rest can reach 13000 + 19200:
 * never clipped. */
#define SPK 13000
#define SB_GAIN 150
#define SOON 9545u			/* 8 ms: a block started so soon after the last one follows it without a gap */

enum { PLAY, DEAF, RECORD, SILENCE };	/* DEAF: ADPCM, fetched but not decoded: time goes by and nothing is heard; SILENCE: command 80h, no DMA */
static struct {
	u64 t;				/* time of the next sample, 16 bits of fraction */
	u32 step, step8, spk_k;		/* timer clocks a sample, 16 and 8 bits of fraction; speaker level a clock */
	u32 quiet;			/* samples since the last sound */
	int32_t dc, lp;			/* filters */
	/* DSP */
	u8 reset, cmd, need, have, arg[2], out[8], n_out, last_out, e2;
	u8 voice, uart, paused;
	u8 playing, autoinit, kind;	/* PLAY ... */
	u8 high_speed;
	u32 block, left;		/* bytes - 1 as set by 48h; bytes to go */
	u8 tc; u8 per_byte;		/* time constant; samples in a byte (ADPCM) */
	u32 per, inv;			/* timer clocks a byte, 16 bits of fraction; 2^40 / per */
	u32 frac;			/* since cur was fetched */
	int32_t cur, prev;		/* -128 .. 127 */
	u64 t_end; u8 ended;		/* when the last block ran out */
	/* channel 1 of the 8237 */
	u16 base[2]; u8 mode, masked, status;
} S;

/* as pit_clock() in machine.c */
static u64 SND_HOT clock_now(void)
{
	u64 t = now_us();
	u32 hi = t >> 32, lo = (u32)t;
	return t + (u64)hi * 829710372u + (((u64)lo * 829710372u) >> 32);
}

static void irq(void) { snd_stat.sb_irqs++; pic_raise(SB_IRQ); }

static void SND_HOT fetch(void)		/* the next byte through DMA channel 1 */
{
	S.prev = S.cur;
	if (!S.playing || S.paused) return;
	if (S.kind == SILENCE) { S.cur = 0; goto count; }
	if (S.masked) { snd_stat.sb_stall++; return; }
	u32 a = (u32)M.dma_page[3] << 16 | M.dma[0][2];
	if (S.kind == RECORD) { if (a < M.cfg.mem_size) M.cfg.mem[a] = 0x80; }
	else S.cur = S.kind == DEAF ? 0 : a < M.cfg.mem_size ? M.cfg.mem[a] - 128 : 0;
	M.dma[0][2] += S.mode & 0x20 ? -1 : 1;
	if (!M.dma[0][3]--) {			/* terminal count */
		S.status |= 2;
		if (S.mode & 0x10) { M.dma[0][2] = S.base[0]; M.dma[0][3] = S.base[1]; } else S.masked = 1;
	}
	snd_stat.sb_bytes++;
count:
	if (--S.left) return;
	snd_stat.sb_blocks++;
	if (S.autoinit) S.left = S.block + 1;
	else { S.playing = 0; S.high_speed = 0; S.ended = 1; S.t_end = S.t >> 16; }
	irq();
}

/* how much of the time from e to e + step8 the speaker's line is up; both have 8 bits of fraction, e is brought on */
static u32 SND_HOT spk_high(const pit_ch *c, u32 *e, u32 step)
{
	u32 n = c->n << 8, h, up = 0;
	if (c->mode == 3) {
		if (c->n < 100) return step / 2;	/* above 12 kHz: not to be heard, only its middle */
		h = (c->n + 1) / 2 << 8;
		while (step) {
			u32 d = (*e < h ? h : n) - *e;
			if (d > step) d = step;
			if (*e < h) up += d;
			step -= d;
			if ((*e += d) == n) *e = 0;
		}
		return up;
	}
	/* one shot: up when the count is through */
	u32 a = *e; *e = a + step < 0x80000000u ? a + step : a;
	return a >= n ? step : a + step <= n ? 0 : a + step - n;
}

static void SND_HOT render(u64 now, int all)	/* everything up to `now'; not beyond the end of a block that may be continued, unless `all' */
{
	if (!snd_busy) return;
	u64 to = now << 16;
	if (!S.playing && S.ended) {
		if (all || now - S.t_end > SOON) S.ended = 0;
		else return;
	}
	if (to < S.t) return;
	u64 behind = to - S.t;
	if (behind >> 16 > 4 * 1193182u) { S.t = to; behind = 0; }		/* stood still for 4 s */
	u32 n = 0, step = S.step, w = snd_ring.w, room = snd_ring.buf ? snd_ring.mask + 1 - (w - snd_ring.r) : 0;
	pit_ch *c = &M.pit[2];
	u32 e = 0; int kind = 0, osc = 0;		/* the speaker: 0 down, 1 up, 2 changing */
	if (snd_spk_on) {
		if (!c->n) kind = c->mode != 0;
		else if (!c->gate) kind = c->mode ? 1 : c->held >= c->n;
		else if (c->mode == 2 || c->mode > 3) kind = 1;
		else {
			kind = 2;
			u64 el = (S.t >> 16) > c->start ? S.t - (c->start << 16) : 0;
			if (c->mode == 3) { osc = c->n >= 100; e = (u32)((el >> 8) % (c->n << 8)); }
			else e = el >> 8 > 0x7fffffff ? 0x7fffffff : (u32)(el >> 8);
		}
	}
	while (behind >= step) {
		behind -= step; S.t += step;
		int32_t x = 0, y;
		if (kind) x = kind == 1 ? SPK : (int32_t)(spk_high(c, &e, S.step8) * S.spk_k >> 16);
		S.lp += (x - S.lp) / 2;				/* rounds a square wave's corners: 6 dB an octave from 2.4 kHz */
		x = S.lp;
		if (S.per) {
			S.frac += step;
			while (S.frac >= S.per) {
				S.frac -= S.per;
				fetch();
			}
			y = S.prev * 256 + (S.cur - S.prev) * (int32_t)((u64)S.frac * S.inv >> 32);
			if (S.voice) x += y * SB_GAIN / 256;
		}
		S.dc += ((x << 8) - S.dc) >> 7;			/* 28 Hz: a line that stays up is no sound */
		y = x - (S.dc >> 8);
		if (y > snd_stat.peak) snd_stat.peak = y;
		if (y > 40 || y < -40) S.quiet = 0; else S.quiet++;
		if (n < room) { snd_ring.buf[(w + n) & snd_ring.mask] = y; n++; }
		else snd_stat.full++;
		snd_stat.made++;
		if (S.ended && !S.playing && !all) break;
	}
	if (n) { __sync_synchronize(); snd_ring.w = w + n; }
	if (S.quiet > 256 && !osc && (!S.playing || S.paused || S.masked) && !S.ended) {	/* Windows leaves its last block paused */
		 snd_busy = 0; __sync_synchronize(); snd_ring.open = 0;
	}
}
static void on(u64 now, int spk)	/* a source begins; the samples start here if all was silent */
{
	S.quiet = 0;
	if (snd_busy) return;
	if (spk) { S.lp = SPK / 2; S.dc = SPK / 2 << 8; }	/* the line will go up and down about its middle: no thump at the start */
	S.t = now << 16;
	snd_stat.starts++;
	snd_busy = 1;
	snd_ring.open = 1;
}

void SND_HOT snd_poll(void)
{
	u64 t = clock_now();
	if (t - (S.t >> 16) >= 400) render(t, 0);	/* some 8 samples at a time */
}
void SND_HOT snd_sync(void)
{
	u64 t = clock_now();
	render(t, 1);
	if (snd_spk_on) on(t, 1);
}
void snd_port61(u8 v)
{
	u8 b = v >> 1 & 1;
	if (!((v ^ M.port61) & 3) || !(b | snd_spk_on)) return;
	u64 t = clock_now();
	render(t, 1);
	if (b && !snd_spk_on) snd_stat.spk++;
	snd_spk_on = b;
	on(t, 1);
}

/* ---- 8237, controller 1 */
void snd_dma(int r, u8 v)
{
	if (r == 2 || r == 3) S.base[r - 2] = M.dma[0][r];
	else if (r == 10) { if ((v & 3) == 1) S.masked = v >> 2 & 1; }
	else if (r == 11) { if ((v & 3) == 1) S.mode = v; }
	else if (r == 13) { S.masked = 1; S.status = 0; }
	else if (r == 14) S.masked = 0;
	else if (r == 15) S.masked = v >> 1 & 1;
	if (r >= 10 && S.playing && !S.masked && !S.paused) on(clock_now(), 0);	/* it had stopped for want of data */
}
void snd_dma_look(int r) { (void)r; if (S.playing) render(clock_now(), 0); }
u8 snd_dma_status(void) { u8 v = S.status; S.status = 0; return v; }

/* ---- the DSP */
static void answer(u8 v) { if (S.n_out < sizeof S.out) S.out[S.n_out++] = v; }
static void rate(void)			/* from the time constant */
{
	u32 us = (256 - S.tc) * (S.per_byte ? S.per_byte : 1);
	snd_stat.sb_period = us;
	S.per = (u32)((u64)us * 78196412u / 1000u);		/* 1.193182 * 65536 */
	S.inv = (u32)(((u64)1 << 40) / S.per);
	if (S.frac >= S.per) S.frac = 0;
}
static void play(u32 bytes, int autoinit, int per_byte, int kind)
{
	u64 now = clock_now();
	int follows = S.ended && !S.playing && snd_busy && now - S.t_end <= SOON;
	if (!follows) render(now, 1);
	S.per_byte = per_byte; rate();
	S.left = bytes; S.autoinit = autoinit; S.kind = kind;
	S.paused = 0; S.playing = 1; S.ended = 0;
	on(now, 0);
	if (!follows) S.frac = S.per - 1;	/* the first byte at once */
}
static u8 args(u8 c)
{
	switch (c) {
	case 0x14: case 0x16: case 0x17: case 0x24: case 0x48: case 0x74: case 0x75: case 0x76: case 0x77: case 0x80: return 2;
	case 0x10: case 0x38: case 0x40: case 0xe0: case 0xe2: case 0xe4: return 1;
	}
	return 0;
}
static void command(void)
{
	u32 n = (S.arg[0] | S.arg[1] << 8) + 1u;
	switch (S.cmd) {
	case 0x10: {					/* one sample, now */
		u64 now = clock_now();
		render(now, 1); on(now, 0);
		S.prev = S.cur = S.arg[0] - 128;
		if (!S.per) rate();
		break; }
	case 0x14: play(n, 0, 1, PLAY); break;
	case 0x16: case 0x17: play(n, 0, 4, DEAF); break;
	case 0x74: case 0x75: play(n, 0, 2, DEAF); break;
	case 0x76: case 0x77: play(n, 0, 3, DEAF); break;
	case 0x1c: case 0x90: play(S.block + 1, 1, 1, PLAY); S.high_speed = S.cmd == 0x90; break;
	case 0x91: play(S.block + 1, 0, 1, PLAY); S.high_speed = 1; break;
	case 0x1f: play(S.block + 1, 1, 4, DEAF); break;
	case 0x7d: play(S.block + 1, 1, 2, DEAF); break;
	case 0x7f: play(S.block + 1, 1, 3, DEAF); break;
	case 0x24: play(n, 0, 1, RECORD); break;
	case 0x2c: case 0x98: play(S.block + 1, 1, 1, RECORD); break;
	case 0x99: play(S.block + 1, 0, 1, RECORD); break;
	case 0x20: answer(0x80); break;			/* a microphone in a silent room */
	case 0x30: case 0x31: break;			/* MIDI in: nobody plays; the driver for the 1.0 switches it on and off with 31h */
	case 0x34: case 0x35: case 0x36: case 0x37: S.uart = 1; break;
	case 0x38: break;				/* MIDI out: nobody there */
	case 0x40: render(clock_now(), 0); S.tc = S.arg[0]; rate(); break;
	case 0x48: S.block = n - 1; break;
	case 0x80: play(n, 0, 1, SILENCE); break;
	case 0xd0: render(clock_now(), 0); S.paused = 1; break;
	case 0xd4: { u64 now = clock_now(); render(now, 0); S.paused = 0; if (S.playing) on(now, 0); break; }
	case 0xd1: render(clock_now(), 0); S.voice = 1; break;
	case 0xd3: render(clock_now(), 0); S.voice = 0; break;
	case 0xd8: answer(S.voice ? 0xff : 0); break;
	case 0xda: S.autoinit = 0; break;
	case 0xe0: answer(~S.arg[0]); break;
	case 0xe1: answer(SB_DSP >> 8); answer(SB_DSP & 0xff); break;
	case 0xe4: S.e2 = S.arg[0]; break;
	case 0xe8: answer(S.e2); break;
	case 0xf2: irq(); break;
	case 0xf8: answer(0); break;
	default:
		snd_stat.sb_unknown = (snd_stat.sb_unknown + 1) & 0xffffff; snd_stat.sb_unknown |= (u32)S.cmd << 24;
		pc_log('s', S.cmd, 0);
	}
}
static void dsp_reset(void)
{
	render(clock_now(), 0);
	S.playing = S.paused = S.ended = S.uart = S.need = S.n_out = S.high_speed = S.voice = S.autoinit = 0;
	S.cur = S.prev = 0;
}
u8 sb_read(int port)
{
	switch (port & 15) {
#if PC_ADLIB
	case 8: case 9: return adlib_read(port);
#endif
	case 0xa:
		if (S.n_out) { S.last_out = S.out[0]; memmove(S.out, S.out + 1, --S.n_out); }
		return S.last_out;
	case 0xc: return 0x7f;				/* always ready for the next */
	case 0xe: return S.n_out ? 0xff : 0x7f;		/* and takes the interrupt back */
	}
	return 0xff;					/* no CMS chips, no mixer */
}
void sb_write(int port, u8 v)
{
#if PC_ADLIB
	if ((port & 14) == 8) { adlib_write(port, v); return; }
#endif
	if ((port & 15) == 6) {
		if (v & 1) S.reset = 1;
		else if (S.reset) { S.reset = 0; snd_stat.sb_reset++; dsp_reset(); answer(0xaa); }
		return;
	}
	if ((port & 15) != 0xc || S.uart || S.high_speed) return;
	if (S.need) {
		S.arg[S.have++] = v;
		if (S.have < S.need) return;
	} else {
		S.cmd = v; S.have = 0; S.arg[0] = S.arg[1] = 0;
		snd_stat.cmd[snd_stat.sb_cmds++ & 15] = v;
		if ((S.need = args(v))) return;
	}
	S.need = 0;
	command();
}

void snd_reset(void)
{
	render(clock_now(), 1);
	snd_busy = snd_spk_on = 0; snd_ring.open = 0;
	memset(&S, 0, sizeof S);
	S.masked = 1;
	u32 mhz = snd_ring.millihz ? snd_ring.millihz : 22200000u;
	S.step = (u32)((((u64)1193181667u << 16) + mhz / 2) / mhz);
	S.step8 = S.step >> 8;
	S.spk_k = ((u32)SPK << 16) / S.step8;
}
