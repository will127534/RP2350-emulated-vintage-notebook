/* membench.c: how fast 64 KB can be copied and filled in the PSRAM, for REP MOVS / REP STOS. Results in `res' (cycles for 64 KB), read with
 * the probe. PSRAM behind the 16 KB cache (8-byte lines, a write first reads its line) against the uncached window, which
 * lets the QSPI interface run long bursts. */
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/structs/m33.h"
#include "hardware/structs/qmi.h"
#include "hardware/xip_cache.h"
#include "hardware/sync.h"
#include "rp2_psram.h"
#define N 65536u
#define A ((uint32_t *)0x11100000)
#define B ((uint32_t *)0x11300000)
#define F(f) __noinline __not_in_flash_func(f)
struct { volatile uint32_t magic, done; uint32_t cyc[16], ok[16]; } res __attribute__((aligned(16)));
static uint32_t buf[64];
static inline uint32_t cyc(void) { return m33_hw->dwt_cyccnt; }
static inline void cp32(uint32_t *d, const uint32_t *s)	/* 32 bytes */
{
	__asm__ volatile("ldmia %1, {r2-r9}\n stmia %0, {r2-r9}" : : "r"(d), "r"(s) : "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "memory");
}
static inline void inval(const uint32_t *p, uint32_t n)	/* drop the cache lines of n bytes; op 2 = by address */
{
	for (uintptr_t a = (uintptr_t)p + 0x08000000 + 2, e = a + n; a < e; a += 8) *(volatile uint8_t *)a = 0;
	__dsb();
}
static inline void clean(const uint32_t *p, uint32_t n)
{
	for (uintptr_t a = (uintptr_t)p + 0x08000000 + 3, e = a + n; a < e; a += 8) *(volatile uint8_t *)a = 0;
	__dsb();
}
#define UNC(p) ((uint32_t *)((uintptr_t)(p) + 0x04000000))
static void F(c1)(uint32_t *d, const uint32_t *s) { for (uint32_t i = 0; i < N / 4; i++) d[i] = s[i]; }
static void F(c2)(uint32_t *d, const uint32_t *s) { for (uint32_t i = 0; i < N / 4; i += 8) cp32(d + i, s + i); }
static void F(c3)(uint32_t *d, const uint32_t *s)
{
	for (uint32_t i = 0; i < N / 4; i += 64) { for (int k = 0; k < 64; k += 8) cp32(buf + k, s + i + k); for (int k = 0; k < 64; k += 8) cp32(d + i + k, buf + k); }
}
static void F(c4)(uint32_t *d, const uint32_t *s)
{
	for (uint32_t i = 0; i < N / 4; i += 64) {
		for (int k = 0; k < 64; k += 8) cp32(buf + k, s + i + k);
		inval(d + i, 256);
		for (int k = 0; k < 64; k += 8) cp32(UNC(d + i + k), buf + k);
	}
}
static void F(c5)(uint32_t *d, const uint32_t *s)
{
	for (uint32_t i = 0; i < N / 4; i += 64) {
		clean(s + i, 256);
		for (int k = 0; k < 64; k += 8) cp32(buf + k, UNC(s + i + k));
		inval(d + i, 256);
		for (int k = 0; k < 64; k += 8) cp32(UNC(d + i + k), buf + k);
	}
}
static void F(f1)(uint32_t *d, uint32_t v) { for (uint32_t i = 0; i < N / 4; i++) d[i] = v; }
static void F(f2)(uint32_t *d, uint32_t v) { for (int k = 0; k < 64; k++) buf[k] = v; for (uint32_t i = 0; i < N / 4; i += 64) { inval(d + i, 256); for (int k = 0; k < 64; k += 8) cp32(UNC(d + i + k), buf + k); } }
static uint32_t F(r1)(const volatile uint32_t *s) { uint32_t x = 0; for (uint32_t i = 0; i < N / 4; i++) x += s[i]; return x; }
static uint32_t F(r2)(const volatile uint32_t *s) { uint32_t x = 0, a = 0; for (uint32_t i = 0; i < 4096; i++) { x += s[a >> 2]; a = (a + 40504 * 3) & (1048576 - 8); } return x; }

int main(void)
{
	vreg_set_voltage(VREG_VOLTAGE_1_20); sleep_ms(2);
	psram_prepare_flash_qmi_for_sys_clock(300000000u);
	set_sys_clock_khz(300000, true);
	psram_init(0);
	m33_hw->demcr |= M33_DEMCR_TRCENA_BITS; m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
	static void (*const cp[])(uint32_t *, const uint32_t *) = { NULL, c1, c2, c3, c4, c5 };
	volatile uint32_t sink;
	for (int t = 0; t < 6; t++) {
		for (uint32_t i = 0; i < N / 4 + 64; i++) { A[i] = i * 2654435761u + t; B[i] = ~i; }
		xip_cache_clean_all(); xip_cache_invalidate_all();
		for (uint32_t i = 0; i < 2048; i++) { B[i] = 7; A[N / 4 - 1 - i] ^= 0x55; }	/* dirty lines on both sides */
		uint32_t c = cyc();
		if (!t) memmove(B, A, N); else cp[t](B, A);
		res.cyc[t] = cyc() - c;
		uint32_t ok = 1;
		for (uint32_t i = 0; i < N / 4; i++) ok &= B[i] == ((i * 2654435761u + t) ^ (i >= N / 4 - 2048 ? 0x55 : 0));
		for (uint32_t i = N / 4; i < N / 4 + 64; i++) ok &= B[i] == ~i;
		res.ok[t] = ok;
	}
	for (int t = 6; t < 9; t++) {
		xip_cache_clean_all(); xip_cache_invalidate_all();
		for (uint32_t i = 0; i < 2048; i++) B[i] = 7;
		uint32_t c = cyc();
		if (t == 6) memset(B, 0x11 * t, N); else if (t == 7) f1(B, 0x11111111u * t); else f2(B, 0x11111111u * t);
		res.cyc[t] = cyc() - c;
		uint32_t ok = 1;
		for (uint32_t i = 0; i < N / 4; i++) ok &= B[i] == 0x11111111u * t;
		res.ok[t] = ok;
	}
	xip_cache_clean_all(); xip_cache_invalidate_all();
	uint32_t c = cyc(); sink = r1(A); res.cyc[9] = cyc() - c;		/* reading in a row */
	c = cyc(); sink = r2(A); res.cyc[10] = cyc() - c;			/* 4096 single misses */
	c = cyc(); sink = r2((const uint32_t *)0x10100000); res.cyc[11] = cyc() - c;	/* the same in flash */
	(void)sink;
	res.magic = 0x4d454d42; res.done = 1;
	for (;;) {}
}
