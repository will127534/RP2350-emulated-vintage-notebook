/* vnbvga.c: registers and video memory. See vnbvga.h and README.md. */
#include <string.h>
#include "vnbvga.h"

#ifndef VNBVGA_HOT
#define VNBVGA_HOT			/* on the RP2350: __attribute__((section(".time_critical.vga"))) */
#endif
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

enum { PLANAR, CHAIN4, ODDEVEN, FLAT };

/* bit n of the index to all of byte n */
static const uint32_t spread4[16] = {
	0x00000000, 0x000000ff, 0x0000ff00, 0x0000ffff, 0x00ff0000, 0x00ff00ff, 0x00ffff00, 0x00ffffff,
	0xff000000, 0xff0000ff, 0xff00ff00, 0xff00ffff, 0xffff0000, 0xffff00ff, 0xffffff00, 0xffffffff
};
static inline uint32_t ror32(uint32_t x, unsigned n) { return (x >> n) | (x << ((32 - n) & 31)); }

/* Chain-4. On an IBM VGA the byte at A0000 + a is plane a & 3 at the VGA address a & ~3: only every fourth address of a plane is used, and the CRT controller
 * counts by four ("doubleword mode", CR14 bit 6). Windows' VDD saves and restores the pages of a DOS box by that rule. So that the 64 KB still lie in a row in
 * our memory, all of it is stored turned while chain-4 is on: the word of VGA address A at (A >> 2) | (A & 3) << 14. This does the turning, when bit 3 of SR4
 * changes (mode sets, a game that switches chain-4 off, the VDD). In place, along the cycles (at most 8 long). VNBVGA_TURN=0: never, as a Tseng does it. */
static void turn(vnbvga_t *v, int on)
{
#if VNBVGA_TURN
	unsigned k = on ? 2 : 14;		/* turn 16 bits right by 2, or back */
	uint32_t *w = v->vram;
#define T(x) (((x) >> k | (x) << (16 - k)) & 0xffff)
	for (uint32_t i = 1; i < 0xffff; i++) {
		uint32_t j = T(i);
		while (j > i) j = T(j);
		if (j != i || T(i) == i) continue;	/* begun at the lowest of the cycle */
		uint32_t t = w[i];
		do { j = T(j); uint32_t u = w[j]; w[j] = t; t = u; } while (j != i);
	}
#undef T
	memset((void *)v->dirty, 1, sizeof v->dirty);
	v->font_touched = 1;
#endif
}

/* When a byte written ends unchanged in one plane, in planes 0-1 or 2-3, or in all four, and nowhere else (write mode 0 with nothing
 * switched on, which is how 256-colour games with chain-4 off draw), or in chain-4's row of bytes, the CPU core may do it alone. */
static void window(vnbvga_t *v)
{
	static const uint8_t size[16] = { 0, 1, 1, 2, 1, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 4 }, first[16] = { 0, 0, 1, 0, 2, 0, 0, 0, 3, 0, 0, 0, 2, 0, 0, 0 };
	unsigned m = v->sr[2];
	int c4 = v->kind == CHAIN4;

	v->win.len = 0;
	if (c4 ? m != 15 : v->kind != PLANAR || v->wmode || v->func || v->rot || v->setmask || v->bitmask != 0xffffffff || !size[m]) return;
	if (c4 || m & 4) v->font_touched = 1;
	v->win.pa = v->win_start;
	v->win.host = (uint8_t *)v->vram + (c4 ? 0 : first[m]);
	v->win.dirty = v->dirty;
	v->win.shift = c4 ? 0 : 2;
	v->win.dshift = c4 ? 8 : 6;
	v->win.size = c4 ? 1 : size[m];
	v->win.len = v->win_size;
}

/* The registers that decide where and how the CPU's accesses go. */
static void fold(vnbvga_t *v)
{
	static const uint32_t start[4] = { 0xa0000, 0xa0000, 0xb0000, 0xb8000 }, size[4] = { 0x20000, 0x10000, 0x8000, 0x8000 };
	unsigned map = (v->gr[6] >> 2) & 3, mode = v->gr[5];

	v->kind = (v->sr[4] & 8) ? CHAIN4 : (mode & 0x10) ? ODDEVEN : PLANAR;
	v->win_start = start[map];
	v->win_size = (v->msr & 2) ? size[map] : 0;
	/* 64 K addresses of four planes is all there is; chain-4 reaches a quarter of them. A VGA has 16 address lines to its memory, so
	 * in the 128 K window (GR6 map 0) B0000-BFFFF is A0000-AFFFF once more. Only odd/even addressing uses the 17th line. */
	v->mirror = 0;
	if (v->kind <= CHAIN4 && v->win_size > 0x10000) {
		v->win_size = 0x10000;
		v->mirror = 1;
	}
	v->wmode = mode & 3;
	v->rmode1 = (mode >> 3) & 1;
	v->nibble = v->wmode == 2;
	v->rot = v->gr[3] & 7;
	v->func = v->gr[3] >> 3;
	v->rshift = 8 * (v->gr[4] & 3);
	v->oe_plane = v->gr[4] & 2;
	v->setval = spread4[v->gr[0]];
	v->setmask = spread4[v->gr[1]];
	v->ccval = spread4[v->gr[2]];
	v->ccmask = spread4[v->gr[7]];
	v->bitmask = v->gr[8] * 0x01010101u;
	v->wmask = spread4[v->sr[2]];
	v->stale = 1;
	window(v);
}

/* Every planar write is new = (E & p) ^ q, E being the CPU's byte on all four planes (rotated; or, in write mode 2, its
 * low four bits spread over them). With D the data after set/reset, L the latch and B the bit mask, the function and
 * the bit mask together are (D & X) ^ Y:
 *	replace: D&B ^ L&~B	and: D&(L&B) ^ L&~B	or: D&(B&~L) ^ L	xor: D&B ^ L
 * and D = (E & ~enable) | (set/reset & enable) goes into p and q. Write mode 3: the bits of B&E take F = f(set/reset, L),
 * the others L, which is E & (B & (F^L)) ^ L. Write mode 1: p = 0, q = L. */
static void VNBVGA_HOT work_out_pq(vnbvga_t *v)
{
	uint32_t l = v->latch, b = v->bitmask, x, y;

	v->stale = 0;
	if (v->wmask & 0x00ff0000)
		v->font_touched = 1;		/* plane 2 holds the fonts */
	if (v->wmode == 1) {
		v->p = 0; v->q = l;
		return;
	}
	if (v->wmode == 3) {
		uint32_t f = v->setval;
		if (v->func == 1) f &= l; else if (v->func == 2) f |= l; else if (v->func == 3) f ^= l;
		v->p = b & (f ^ l); v->q = l;
		return;
	}
	switch (v->func) {
	default: x = b; y = l & ~b; break;
	case 1: x = l & b; y = l & ~b; break;
	case 2: x = b & ~l; y = l; break;
	case 3: x = b; y = l; break;
	}
	if (v->wmode == 0) {
		v->p = x & ~v->setmask;
		v->q = (x & v->setval & v->setmask) ^ y;
	} else {
		v->p = x; v->q = y;
	}
}

static inline uint32_t expand(const vnbvga_t *v, uint8_t val)
{
	return v->nibble ? spread4[val & 15] : ror32(val * 0x01010101u, v->rot);
}

void VNBVGA_HOT vnbvga_mem_write(vnbvga_t *v, uint32_t addr, uint8_t val)
{
	uint32_t a = addr - v->win_start;

	if (unlikely(a >= v->win_size)) {
		if (!v->mirror || a >= 0x20000)
			return;
		a &= 0xffff;
	}
	if (likely(v->kind == PLANAR)) {
		if (v->stale)
			work_out_pq(v);
		uint32_t *d = v->vram + a, r = (expand(v, val) & v->p) ^ v->q, m = v->wmask;
		if (m != 0xffffffff)
			r = *d ^ ((*d ^ r) & m);
		*d = r;
		v->dirty[a >> 6] = 1;
	} else if (v->kind == ODDEVEN) {
		unsigned plane = v->oe_plane | (a & 1);
		if (v->sr[2] >> plane & 1) {
			((uint8_t *)(v->vram + (a >> 1)))[plane] = val;
			v->dirty[a >> 7] = 1;
			if (plane == 2) v->font_touched = 1;
		}
	} else if (v->kind == FLAT) {
		v->flat_buf[a] = val;
	} else if (v->sr[2] >> (a & 3) & 1) {
		((uint8_t *)v->vram)[a] = val;
		v->dirty[a >> 8] = 1;
		v->font_touched = 1;
	}
}

uint8_t VNBVGA_HOT vnbvga_mem_read(vnbvga_t *v, uint32_t addr)
{
	uint32_t a = addr - v->win_start;

	if (unlikely(a >= v->win_size)) {
		if (!v->mirror || a >= 0x20000)
			return 0xff;
		a &= 0xffff;
	}
	if (likely(v->kind == PLANAR)) {
		uint32_t l = v->vram[a];
		v->latch = l;
		v->stale = 1;
		if (!v->rmode1)
			return l >> v->rshift;
		l = (l ^ v->ccval) & v->ccmask;
		l |= l >> 16;
		return ~(l | l >> 8);
	}
	if (v->kind == ODDEVEN)
		return ((uint8_t *)(v->vram + (a >> 1)))[v->oe_plane | (a & 1)];
	if (v->kind == FLAT) {
		v->latch = (v->vram[a] & ~0xffu) | v->flat_buf[a];
		v->stale = 1;
		return v->flat_buf[a];
	}
	return ((uint8_t *)v->vram)[a];
}

/* n bytes from a on, all inside the window and the video memory, in chain-4 with all planes on: plain memory */
static inline uint8_t *linear(vnbvga_t *v, uint32_t addr, uint32_t n)
{
	uint32_t a = addr - v->win_start;
	if (v->kind != CHAIN4 || a >= v->win_size || n > v->win_size - a)
		return 0;
	return (uint8_t *)v->vram + a;
}
static inline void touch(vnbvga_t *v, uint32_t first, uint32_t last)
{
	for (; first <= last; first++)
		v->dirty[first] = 1;
}

void VNBVGA_HOT vnbvga_mem_write16(vnbvga_t *v, uint32_t addr, uint16_t val)
{
	uint8_t *d = v->sr[2] == 15 ? linear(v, addr, 2) : 0;
	if (d) {
		uint32_t a = addr - v->win_start;
		memcpy(d, &val, 2);
		v->font_touched = 1;
		v->dirty[a >> 8] = v->dirty[(a + 1) >> 8] = 1;
		return;
	}
	vnbvga_mem_write(v, addr, val);
	vnbvga_mem_write(v, addr + 1, val >> 8);
}
void VNBVGA_HOT vnbvga_mem_write32(vnbvga_t *v, uint32_t addr, uint32_t val)
{
	uint8_t *d = v->sr[2] == 15 ? linear(v, addr, 4) : 0;
	if (d) {
		uint32_t a = addr - v->win_start;
		memcpy(d, &val, 4);
		v->font_touched = 1;
		v->dirty[a >> 8] = v->dirty[(a + 3) >> 8] = 1;
		return;
	}
	vnbvga_mem_write16(v, addr, val);
	vnbvga_mem_write16(v, addr + 2, val >> 16);
}
uint16_t VNBVGA_HOT vnbvga_mem_read16(vnbvga_t *v, uint32_t addr)
{
	uint8_t lo = vnbvga_mem_read(v, addr);
	return lo | vnbvga_mem_read(v, addr + 1) << 8;
}
uint32_t VNBVGA_HOT vnbvga_mem_read32(vnbvga_t *v, uint32_t addr)
{
	uint16_t lo = vnbvga_mem_read16(v, addr);
	return lo | (uint32_t)vnbvga_mem_read16(v, addr + 2) << 16;
}

void VNBVGA_HOT vnbvga_mem_fill(vnbvga_t *v, uint32_t addr, uint32_t val, unsigned unit, uint32_t count)
{
	uint32_t n = unit * count, a = addr - v->win_start;

	if (!n)
		return;
	if (unit == 1) val = (val & 0xff) * 0x01010101u;
	else if (unit == 2) val = (val & 0xffff) * 0x00010001u;
	if (a < v->win_size && n <= v->win_size - a) {
		if (v->kind == PLANAR) {
			uint32_t *d = v->vram + a, *end = d + n, m = v->wmask, r[4];
			if (v->stale)
				work_out_pq(v);
			for (int i = 0; i < 4; i++)
				r[i] = ((expand(v, val >> (8 * i)) & v->p) ^ v->q) & m;
			touch(v, a >> 6, (a + n - 1) >> 6);
			if (val == ror32(val, 8)) {
				uint32_t w = r[0];
				if (m == 0xffffffff) while (d < end) *d++ = w;
				else for (; d < end; d++) *d = (*d & ~m) | w;
			} else for (unsigned i = 0; d < end; d++, i++)
				*d = (*d & ~m) | r[i & 3];
			return;
		}
		if (v->kind == CHAIN4 && v->sr[2] == 15) {
			uint8_t *d = (uint8_t *)v->vram + a;
			touch(v, a >> 8, (a + n - 1) >> 8);
			v->font_touched = 1;
			if (val == ror32(val, 8)) memset(d, val, n);
			else for (uint32_t i = 0; i < n; i++) d[i] = val >> (8 * (i & 3));
			return;
		}
		if (v->kind == ODDEVEN && !v->oe_plane && (v->sr[2] & 3) == 3 && !(a & 1) && !(n & 1) && unit > 1) {
			/* REP STOSW of a character and its attribute: how screens are cleared */
			uint32_t *d = v->vram + (a >> 1);
			touch(v, a >> 7, (a + n - 1) >> 7);
			for (uint32_t i = 0; i < n / 2; i++)
				d[i] = (d[i] & 0xffff0000) | ((i & 1 ? val >> 16 : val) & 0xffff);
			return;
		}
	}
	for (uint32_t i = 0; i < n; i++)
		vnbvga_mem_write(v, addr + i, val >> (8 * (i & 3)));
}

void VNBVGA_HOT vnbvga_mem_write_run(vnbvga_t *v, uint32_t addr, const uint8_t *src, uint32_t n)
{
	uint32_t a = addr - v->win_start;

	if (!n)
		return;
	if (a < v->win_size && n <= v->win_size - a) {
		if (v->kind == PLANAR && !v->nibble) {
			uint32_t *d = v->vram + a, m = v->wmask;
			if (v->stale)
				work_out_pq(v);
			uint32_t p = v->p & m, q = v->q & m;
			unsigned rot = v->rot;
			touch(v, a >> 6, (a + n - 1) >> 6);
			if (v->win.len && v->win.size == 1) {	/* one plane, as it is */
				uint8_t *b = v->win.host + 4 * a;
				for (; n >= 4; n -= 4, b += 16, src += 4) { b[0] = src[0]; b[4] = src[1]; b[8] = src[2]; b[12] = src[3]; }
				for (; n; n--, b += 4) *b = *src++;
			} else if (m == 0xffffffff)
				while (n--) *d++ = (ror32(*src++ * 0x01010101u, rot) & p) ^ q;
			else for (; n--; d++)
				*d = (*d & ~m) | ((ror32(*src++ * 0x01010101u, rot) & p) ^ q);
			return;
		}
		if (v->kind == CHAIN4 && v->sr[2] == 15) {
			touch(v, a >> 8, (a + n - 1) >> 8);
			v->font_touched = 1;
			memcpy((uint8_t *)v->vram + a, src, n);
			return;
		}
	}
	while (n--)
		vnbvga_mem_write(v, addr++, *src++);
}

void VNBVGA_HOT vnbvga_mem_read_run(vnbvga_t *v, uint32_t addr, uint8_t *dst, uint32_t n)
{
	uint8_t *s = linear(v, addr, n);
	uint32_t a = addr - v->win_start;

	if (s) {
		memcpy(dst, s, n);
	} else if (n && v->kind == PLANAR && !v->rmode1 && a < v->win_size && n <= v->win_size - a) {
		const uint8_t *b = (uint8_t *)(v->vram + a) + v->rshift / 8;
		v->latch = v->vram[a + n - 1];
		v->stale = 1;
		for (; n--; b += 4) *dst++ = *b;
	} else while (n--)
		*dst++ = vnbvga_mem_read(v, addr++);
}

void VNBVGA_HOT vnbvga_mem_copy(vnbvga_t *v, uint32_t dst, uint32_t src, unsigned unit, uint32_t count, int down)
{
	int32_t step = down ? -(int32_t)unit : (int32_t)unit;

	if (unit == 1 && count && v->kind == PLANAR && v->wmode == 1) {
		/* the latched copy: scrolling, and pictures kept in unseen video memory */
		uint32_t d = dst - v->win_start, s = src - v->win_start, n = count - 1, w = v->win_size;
		int in = down ? d < w && s < w && n <= d && n <= s : d < w && s < w && n < w - d && n < w - s;
		if (in) {
			uint32_t *pd = v->vram + d, *ps = v->vram + s, m = v->wmask, l = 0;
			if (down) touch(v, (d - n) >> 6, d >> 6); else touch(v, d >> 6, (d + n) >> 6);
			if (m & 0x00ff0000) v->font_touched = 1;
			if (m == 0xffffffff) for (; count--; pd += step, ps += step) { l = *ps; *pd = l; }
			else for (; count--; pd += step, ps += step) { l = *ps; *pd = (*pd & ~m) | (l & m); }
			v->latch = l;
			v->stale = 1;
			return;
		}
	}
	for (; count--; dst += step, src += step) {
		if (unit == 1) vnbvga_mem_write(v, dst, vnbvga_mem_read(v, src));
		else if (unit == 2) vnbvga_mem_write16(v, dst, vnbvga_mem_read16(v, src));
		else vnbvga_mem_write32(v, dst, vnbvga_mem_read32(v, src));
	}
}

/* ---------------------------------------------------------------- the flat path */

/* A byte written goes to plane 0 as it is and nowhere else, a byte read is plane 0; and plane 0 is the picture. */
static int flat_fits(const vnbvga_t *v)
{
	return v->sr[2] == 1				/* map mask: plane 0 only */
		&& !(v->gr[5] & 0x1b)			/* write mode 0, read mode 0, not odd/even */
		&& !(v->sr[4] & 8)			/* not chain-4 */
		&& v->gr[8] == 0xff && !v->gr[3]	/* bit mask, function, rotation */
		&& !(v->gr[1] & 1)			/* no set/reset in plane 0 */
		&& !(v->gr[4] & 3)			/* plane 0 is read */
		&& !(v->gr[6] & 8) && v->msr & 2	/* the window is at A0000 (64 K, or 128 K of which 64 K count) and open */
		&& vnbvga_flat_picture(v);
}
void vnbvga_flat_sync(vnbvga_t *v)
{
	if (v->flat_on)
		for (uint32_t a = 0; a < 0x10000; a++) ((uint8_t *)(v->vram + a))[0] = v->flat_buf[a];
}
void vnbvga_flat_enter(vnbvga_t *v)
{
	if (!v->flat_buf || v->flat_on || !flat_fits(v))
		return;
	for (uint32_t a = 0; a < 0x10000; a++) v->flat_buf[a] = v->vram[a];
	__sync_synchronize();		/* the renderer may be on the other core: first the dots, then the word that they are there */
	v->flat_on = 1;
	v->kind = FLAT;
	v->win.len = 0;
	v->flat_map(v->flat_arg, v->flat_buf);
}
static void flat_leave(vnbvga_t *v)
{
	v->flat_map(v->flat_arg, 0);
	vnbvga_flat_sync(v);
	__sync_synchronize();
	v->flat_on = 0;
	__sync_synchronize();
	/* What the renderer has not seen yet is not known: it looks at everything once. After flat_on, or it could take the flags
	 * away and still draw from flat_buf. */
	memset((void *)v->dirty, 1, sizeof v->dirty);
	fold(v);
}
/* after every register write */
static inline void flat_check(vnbvga_t *v)
{
	if (likely(!v->flat_on)) v->flat_wait = VNBVGA_FLAT_WAIT;
	else if (flat_fits(v)) { v->kind = FLAT; v->win.len = 0; }	/* fold() may have said planar */
	else { flat_leave(v); v->flat_wait = VNBVGA_FLAT_WAIT; }
}
void vnbvga_set_flat(vnbvga_t *v, uint8_t *buf, void (*map)(void *, uint8_t *), void *arg)
{
	if (v->flat_on) flat_leave(v);
	v->flat_buf = map ? buf : 0;
	v->flat_map = map;
	v->flat_arg = arg;
	v->flat_wait = VNBVGA_FLAT_WAIT;
}

/* ---------------------------------------------------------------- ports */

/* 3DAh: bit 3 vertical retrace, bit 0 set while no dots are shown. A scan line is 31.78 us; the frame has as many as the
 * CRT controller says (449: 70 Hz, 525: 60 Hz). The retrace pulse is given as long as the reference makes it, 0.83 ms, not
 * the real 64 us: a host whose clock moves in larger steps would let a guest miss it. */
static uint8_t status1(vnbvga_t *v)
{
	uint32_t total = (v->cr[6] | (v->cr[7] & 1) << 8 | (v->cr[7] & 0x20) << 4) + 2;
	uint32_t shown = (v->cr[0x12] | (v->cr[7] & 2) << 7 | (v->cr[7] & 0x40) << 3) + 1;
	uint32_t t;

	if (!v->now_us) {
		static const uint8_t phase[4] = { 0, 1, 0, 9 };
		return phase[++v->polls >> 4 & 3];
	}
	if (total < 100 || total > 1100) total = 449;
	if (shown + 2 > total) shown = total - 2;
	t = v->now_us(v->now_arg) % (total * 3178 / 100) * 100;
	uint32_t line = t / 3178, left = total * 3178 - t;
	if (left <= 83300 && line >= shown)
		return 9;
	return line >= shown || t % 3178 >= 2542;
}

uint8_t vnbvga_in(vnbvga_t *v, uint16_t port)
{
	uint8_t r;

	if ((port & 0x3f0) == (v->msr & 1 ? 0x3b0 : 0x3d0))
		return 0xff;		/* the CRT controller sits at the other address */
	switch (port) {
	case 0x3c0: return v->ar_flip ? 0 : v->ar_index;
	case 0x3c1: return (v->ar_index & 31) < 0x15 ? v->ar[v->ar_index & 31] : 0;
	case 0x3c4: return v->sr_index;
	case 0x3c5: return v->sr[v->sr_index];
	case 0x3c6: return v->dac_mask;
	case 0x3c7: return v->dac_state;
	case 0x3c8: return v->dac_wr;
	case 0x3c9:
		r = v->dac[v->dac_rd * 3 + v->dac_sub];
		if (++v->dac_sub == 3) { v->dac_sub = 0; v->dac_rd++; }
		return r;
	case 0x3ca: return v->fcr & 0x10;
	case 0x3cc: return v->msr;
	case 0x3ce: return v->gr_index;
	case 0x3cf: return v->gr[v->gr_index];
	case 0x3b4: case 0x3d4: return v->cr_index;
	case 0x3b5: case 0x3d5: return v->cr_index < 0x19 ? v->cr[v->cr_index] : 0;
	case 0x3ba: case 0x3da: v->ar_flip = 0; return status1(v);
	}
	return 0;
}

static inline void reg_write(vnbvga_t *v, uint16_t port, uint8_t val)
{
	static const uint8_t sr_bits[8] = { 3, 0x3d, 15, 0x3f, 14, 0, 0, 0 };
	static const uint8_t gr_bits[16] = { 15, 15, 15, 31, 3, 0x7b, 15, 15, 255 };
	static const uint8_t ar_bits[0x15] = { 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 0xef, 255, 63, 15, 15 };
	unsigned i;

	if (port == 0x3cf) {
		i = v->gr_index;
		v->gr[i] = val &= gr_bits[i];
		if (i == 8) {			/* the one drivers write for every edge */
			v->bitmask = val * 0x01010101u; v->stale = 1;
			if (v->win.len || val == 0xff) window(v);
		}
		else fold(v);
		return;
	}
	if ((port & 0x3f0) == (v->msr & 1 ? 0x3b0 : 0x3d0))
		return;
	switch (port) {
	case 0x3ce: v->gr_index = val & 15; break;
	case 0x3c4: v->sr_index = val & 7; break;
	case 0x3c5:
		i = v->sr_index;
		if (i == 4 && (v->sr[4] ^ val) & 8) {
			if (v->flat_on) flat_leave(v);		/* (plane 0 has to be back first) */
			turn(v, val & 8);
		}
		v->sr[i] = val & sr_bits[i];
		if (i == 2) { v->wmask = spread4[val & 15]; v->stale = 1; window(v); }	/* stale: for font_touched */
		else fold(v);
		break;
	case 0x3c0:
		if (!v->ar_flip) v->ar_index = val & 63;
		else if ((i = v->ar_index & 31) < 0x15) { v->ar[i] = val & ar_bits[i]; v->pal_touched = 1; }
		v->ar_flip ^= 1;
		break;
	case 0x3c2: v->msr = val & 0xef; fold(v); break;
	case 0x3c6: v->dac_mask = val; v->pal_touched = 1; break;
	case 0x3c7: v->dac_rd = val; v->dac_sub = 0; v->dac_state = 3; break;
	case 0x3c8: v->dac_wr = val; v->dac_sub = 0; v->dac_state = 0; break;
	case 0x3c9:
		v->dac_tmp[v->dac_sub] = val & 63;
		if (++v->dac_sub == 3) {
			memcpy(v->dac + 3 * v->dac_wr++, v->dac_tmp, 3);
			v->dac_sub = 0;
			v->pal_touched = 1;
		}
		break;
	case 0x3b4: case 0x3d4: v->cr_index = val; break;
	case 0x3b5: case 0x3d5:
		i = v->cr_index;
		if (i >= 0x19) break;
		if (i <= 7 && (v->cr[0x11] & 0x80)) {	/* locked, but for line compare bit 8 */
			if (i == 7) v->cr[7] = (v->cr[7] & ~0x10) | (val & 0x10);
			break;
		}
		v->cr[i] = val;
		break;
	case 0x3ba: case 0x3da: v->fcr = val & 0x10; break;
	}
}
void VNBVGA_HOT vnbvga_out(vnbvga_t *v, uint16_t port, uint8_t val)
{
	reg_write(v, port, val);
	flat_check(v);
}

/* ---------------------------------------------------------------- the Bochs display interface, 16 colours only */

enum { V_ID, V_XRES, V_YRES, V_BPP, V_ENABLE, V_BANK, V_VWIDTH, V_VHEIGHT, V_XOFF, V_YOFF, V_MEM64K };

uint16_t vnbvga_vbe_in(vnbvga_t *v, uint16_t port)
{
	if (port == 0x1ce)
		return v->vbe_index;
	if (v->vbe[V_ENABLE] & 2) {		/* "what can you do": the panel's size, 4 bits a dot */
		if (v->vbe_index == V_XRES) return 800;
		if (v->vbe_index == V_YRES) return 600;
		if (v->vbe_index == V_BPP) return 4;
	}
	return v->vbe_index < 11 ? v->vbe[v->vbe_index] : 0;
}

void vnbvga_vbe_out(vnbvga_t *v, uint16_t port, uint16_t val)
{
	uint16_t *r = v->vbe;
	unsigned i = v->vbe_index, was = r[V_ENABLE] & 1, h, pitch;

	if (port == 0x1ce) { v->vbe_index = val; return; }
	if (v->flat_on) flat_leave(v);		/* it clears video memory; comes back by itself */
	v->flat_wait = VNBVGA_FLAT_WAIT;
	if (i == V_ID) {
		if (val >= 0xb0c0 && val <= 0xb0c5) r[V_ID] = val;
		return;
	}
	if (i >= V_MEM64K || i == V_BANK)	/* all of a 16-colour picture fits in the window: one bank */
		return;
	if (i == V_ENABLE && r[V_BPP] != 4)
		val &= ~1;			/* 256 colours and up: not here */
	r[i] = val;
	if (!(r[V_ENABLE] & 1))
		return;
	if (i == V_ENABLE && !was) {
		r[V_VWIDTH] = r[V_XRES];
		r[V_VHEIGHT] = r[V_YRES];
		r[V_XOFF] = r[V_YOFF] = 0;
	}
	if ((r[V_XRES] &= ~7) == 0) r[V_XRES] = 8;
	if (r[V_YRES] == 0) r[V_YRES] = 1;
	if ((r[V_VWIDTH] &= ~7) < r[V_XRES]) r[V_VWIDTH] = r[V_XRES];
	pitch = r[V_VWIDTH] / 8;		/* VGA addresses a line */
	v->vbe_start = r[V_XOFF] / 8 + r[V_YOFF] * pitch;
	if (i == V_ENABLE && !was && !(val & 0x80)) {
		uint32_t n = r[V_YRES] * pitch;
		memset(v->vram, 0, n < 0x10000 ? n * 4 : VNBVGA_VRAM);
		v->force = 1;
	}
	/* the VGA's registers, so that the picture is an ordinary planar one */
	h = r[V_YRES] - 1;
	v->gr[6] = (v->gr[6] & ~0x0c) | 5;
	v->gr[5] &= ~0x60;
	v->sr[1] &= ~8;
	v->cr[0x17] |= 3;
	v->cr[0x13] = pitch / 2;
	v->cr[1] = r[V_XRES] / 8 - 1;
	v->cr[0x12] = h;
	v->cr[7] = (v->cr[7] & ~0x42) | ((h >> 7) & 2) | ((h >> 3) & 0x40) | 0x10;
	v->cr[0x18] = 0xff;
	v->cr[9] = (v->cr[9] & ~0x9f) | 0x40;
	fold(v);
}

/* ---------------------------------------------------------------- */

void vnbvga_set_clock(vnbvga_t *v, uint32_t (*now_us)(void *), void *arg)
{
	v->now_us = now_us;
	v->now_arg = arg;
}

void vnbvga_init(vnbvga_t *v, uint8_t *vram, uint32_t vram_size)
{
	/* the registers of mode 3; the BIOS sets them all again, and loads the font and the palette */
	static const uint8_t cr[0x19] = { 0x5f, 0x4f, 0x50, 0x82, 0x55, 0x81, 0xbf, 0x1f, 0, 0x4f, 0x0d, 0x0e, 0, 0, 0, 0,
		0x9c, 0x8e, 0x8f, 0x28, 0x1f, 0x96, 0xb9, 0xa3, 0xff };
	static const uint8_t ar[0x15] = { 0, 1, 2, 3, 4, 5, 0x14, 7, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x0c, 0, 15, 8, 0 };
	static const uint8_t sr[5] = { 3, 0, 3, 0, 2 }, gr[9] = { 0, 0, 0, 0, 0, 0x10, 0x0e, 15, 0xff };

	memset(v, 0, sizeof *v);
	v->vram = (uint32_t *)vram;
	memset(vram, 0, vram_size < VNBVGA_VRAM ? vram_size : VNBVGA_VRAM);
	memcpy(v->cr, cr, sizeof cr);
	memcpy(v->ar, ar, sizeof ar);
	memcpy(v->sr, sr, sizeof sr);
	memcpy(v->gr, gr, sizeof gr);
	for (int i = 0; i < 64; i++) {		/* EGA colour rgbRGB */
		v->dac[3 * i] = (i >> 2 & 1) * 42 + (i >> 5 & 1) * 21;
		v->dac[3 * i + 1] = (i >> 1 & 1) * 42 + (i >> 4 & 1) * 21;
		v->dac[3 * i + 2] = (i & 1) * 42 + (i >> 3 & 1) * 21;
	}
	v->msr = 0x67;
	v->dac_mask = 0xff;
	v->ar_index = 0x20;
	v->vbe[V_ID] = 0xb0c5;
	v->vbe[V_MEM64K] = VNBVGA_VRAM >> 16;
	v->hold_cursor = v->hold_blink = -1;
	v->force = v->pal_touched = v->font_touched = 1;
	fold(v);
}
