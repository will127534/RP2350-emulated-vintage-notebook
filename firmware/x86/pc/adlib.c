/* adlib.c : see adlib.h */
#include "pc_int.h"
#include "adlib.h"
#include "opl2.h"

#ifndef OPL_HOT
#define OPL_HOT
#endif
#ifndef ADLIB_X2
#define ADLIB_X2 1		/* 1: the chip runs at twice the player's rate, which keeps bright sounds from folding back; 0: half the work */
#endif
#ifndef ADLIB_GAIN
#define ADLIB_GAIN 256		/* 256: one channel at its loudest = +/- 4084 */
#endif

struct adlib_stat adlib_stat;
struct adlib_q adlib_q;
#define Q adlib_q

/* ---- the machine's side */
static struct {
	u8 index, regs[256];		/* what the machine wrote */
	volatile u8 want;		/* counted up when the queue was full; the player answers with `have' */
	u8 flags, mask, run, val[2];	/* status bits 6 and 5; register 4's bits; the timers' start values */
	u32 t0[2]; u32 reads;
} AL;
static volatile u8 have;

uint32_t adlib_now(void)
{
	uint64_t (*f)(void) = M.cfg.now_us;	/* the player may ask before the machine is there */
	return f ? (u32)f() : 0;
}
static void send(u8 reg, u8 v)
{
	u8 old = AL.regs[reg];
	AL.regs[reg] = v;
	adlib_stat.writes++;
	if (reg >= 0xb0 && reg <= 0xb8) adlib_stat.keys += (v & ~old) >> 5 & 1;
	else if (reg == 0xbd && v & 0x20) for (u8 b = v & ~old & 31; b; b &= b - 1) adlib_stat.keys++;
	if (AL.want != have) return;
	u32 w = Q.w, n = w - Q.r;
	if (n >= ADLIB_QUEUE) { adlib_stat.over++; AL.want++; return; }
	if (n >= adlib_stat.depth) adlib_stat.depth = n + 1;
	Q.e[w % ADLIB_QUEUE] = adlib_now() >> 5 << 16 | reg << 8 | v;
	__sync_synchronize();
	Q.w = w + 1;
}
/* A timer counts up from its start value every 80 (320) us and sets its bit when it runs over. Programs that look for the card let timer 1 run
 * for one step and then wait: by reading the status some hundred times, about 1 us each on a real bus, or, as MSADLIB.DRV does, with a counting
 * loop of fixed length. Both can be over sooner here than on the PCs they were written for. So the shortest run is through after 20 us, and each
 * read counts as 1 us more. (The chip's steps run on by themselves, so there too a run of one step takes anything up to 80 us.) Longer runs keep
 * to the clock: some programs take their beat from them. */
static void timers(u32 now)
{
	for (int i = 0; i < 2; i++) {
		if (!(AL.run >> i & 1)) continue;
		u32 per = (256 - AL.val[i]) * (i ? 320 : 80), d = now - AL.t0[i];
		if (AL.val[i] == 255 ? d + AL.reads < per / 4 : d < per) continue;
		AL.t0[i] = d < per ? now : d < 1u << 24 ? AL.t0[i] + d - d % per : now;
		AL.reads = 0;
		if (!(AL.mask >> i & 1)) AL.flags |= 0x40 >> i;
	}
}
uint8_t adlib_read(int port)
{
	if (port & 1) return 0xff;
	adlib_stat.status++;
	if (AL.run) { AL.reads++; timers(adlib_now()); }
	if (AL.flags & 0x40) adlib_stat.detect++;
	return AL.flags ? AL.flags | 0x86 : 6;		/* bits 1 and 2 are always set on an OPL2, never on an OPL3 */
}
void adlib_write(int port, uint8_t v)
{
	if (!(port & 1)) { AL.index = v; return; }
	if (AL.index == 2 || AL.index == 3) { AL.val[AL.index - 2] = v; return; }
	if (AL.index != 4) { send(AL.index, v); return; }
	u32 now = adlib_now();
	timers(now);
	if (v & 0x80) { AL.flags = 0; return; }		/* the other bits do not count then */
	AL.mask = (v >> 6 & 1) | (v >> 4 & 2);
	for (int i = 0; i < 2; i++) if (v & ~AL.run & 1 << i) { AL.t0[i] = now; AL.reads = 0; }
	AL.run = v & 3;
}
void adlib_reset(void)
{
	memset(AL.regs, 0, sizeof AL.regs);
	AL.index = AL.flags = AL.mask = AL.run = 0;
	if (AL.want == have) AL.want++;			/* the player clears the chip */
}

/* ---- the player's side */
#define OVER (ADLIB_X2 ? 2 : 1)
#define TAPS 10					/* of the half-band filter, what it needs of the samples before */
static struct {
	u32 per32;				/* samples in 32 us, 16 bits of fraction */
	int32_t dc;
	u8 on;
	int32_t x[TAPS + OPL_CHUNK];
} C;
void adlib_init(uint32_t millihz)
{
	opl_init(millihz * OVER);
	C.per32 = (u32)(((u64)millihz << 21) / 1000000000u);
}
static void OPL_HOT some(int32_t *out, int n)	/* n <= OPL_CHUNK / OVER */
{
	int32_t *x = C.x + TAPS, m = 0, dc = C.dc, peak = adlib_stat.peak;
	for (int i = 0; i < n * OVER; i++) x[i] = 0;
	if (!opl_render(x, n * OVER)) {
		for (int i = -TAPS; i < 0; i++) m |= x[i];
		if (!m && dc > -4096 && dc < 4096) { C.on = 0; C.dc = 0; return; }	/* the filters have run out too */
	} else adlib_stat.samples += n;
	for (int i = 0; i < n; i++) {
#if ADLIB_X2
		const int32_t *p = x + 2 * i;		/* the middle is 5 samples back */
		int32_t s = (256 * p[-5] + 150 * (p[-4] + p[-6]) - 25 * (p[-2] + p[-8]) + 3 * (p[0] + p[-10])) >> 9;
#else
		int32_t s = x[i];
#endif
		dc += ((s << 8) - dc) >> 7;		/* 28 Hz: half waves have a middle that is not 0 */
		s = (s - (dc >> 8)) * ADLIB_GAIN >> 8;
		if (s > peak) peak = s;
		out[i] += s;
	}
	C.dc = dc; adlib_stat.peak = peak;
	for (int i = -TAPS; i < 0; i++) x[i] = x[i + n * OVER];
}
int OPL_HOT adlib_mix(int32_t *out, int n, uint32_t t)
{
	int at = 0, was = C.on, heard = 0;
	for (;;) {
		u32 r = Q.r, to = n;
		if (r != Q.w) {				/* up to the next write's time */
			__sync_synchronize();
			u32 e = Q.e[r % ADLIB_QUEUE];
			int32_t d = (int16_t)((e >> 16) - (t >> 5)) * (int32_t)C.per32 >> 16;
			if (d <= at) {
				opl_write(e >> 8, e);
				Q.r = r + 1; C.on = 1;
				continue;
			}
			if (d < n) to = d;
		} else if (have != AL.want) {		/* writes were lost, or the machine was reset */
			have = AL.want;
			__sync_synchronize();
			for (int i = 0; i < 256; i++) if (opl_reg[i] != AL.regs[i]) opl_write(i, AL.regs[i]);
			C.on = 1;
			continue;
		}
		if (at >= n) break;
		if (!C.on) { if ((int)to == n) break; at = to; continue; }
		int k = (int)to - at;
		if (k > OPL_CHUNK / OVER) k = OPL_CHUNK / OVER;
		some(out + at, k);
		at += k; heard = 1;
	}
	if (C.on || was) {
		u32 v = adlib_stat.voices = opl_voices();
		if (v > adlib_stat.most) adlib_stat.most = v;
	}
	return heard;
}
