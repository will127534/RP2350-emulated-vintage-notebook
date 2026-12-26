/* main.c: speed test of the vnb386 CPU core on the notebook's RP2350B. No display, USB or card: a list of jobs runs, results stay
 * in `results' for the debug probe (run.py). More jobs (and new core modules at MOD_TEXT) may be written through the probe. */
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/sync.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/xip_ctrl.h"
#include "hardware/structs/busctrl.h"
#include "hardware/structs/m33.h"
#include "hardware/xip_cache.h"
#include "rp2_psram.h"
#include "bench.h"

#define RAMF(f) __noinline __time_critical_func(f)
#define PS_CS 0
#define GUEST	((char *)0x11000000)	/* guest memory, 8 MB */
#define SNAP	((uint8_t *)0x11800000)	/* its copy at the start of the measured part */
#define REC(n)	((const uint8_t *)rec_at[n])
extern const uint8_t rec_std[], rec_enh[];
static const uint8_t *const rec_at[2] = { rec_std, rec_enh };

enum { J_REC, J_SYNTH };
enum { F_FULLHASH = 1, F_GUEST_RAM = 2 };
typedef struct {
	uint32_t kind, mod, rec, from, to;	/* mod: flash slot, or 0xffffffff = the module now at MOD_TEXT */
	uint32_t m1_timing;			/* 0 = as the Mac firmware */
	uint32_t state;				/* address of the CPU state, 0 = STATE_DEF */
	uint32_t flags, ev2, ev3;		/* bus events of counters 2 and 3; 0 = XIP accesses */
	uint32_t stride;			/* synthetic guest */
	uint32_t pad;
} Job;
typedef struct {
	Job job;
	uint32_t status;			/* 0 not run, 1 running, 2 done and right, 0x80000000 | n wrong */
	uint32_t insn, us, m1;
	uint64_t cyc, bus[4], hit, acc;
	uint32_t slices, badcp, hash, want;
	uint32_t seg_cyc[32];			/* cycles / 1000 from checkpoint n to n + 1 */
	uint32_t seg_stall[32];
	uint32_t stats[8];
	char name[64];
} Result;
#define NJOB 48
struct {
	volatile uint32_t magic, njobs, done, progress, slice, heartbeat, phase, sys_hz, vreg, psram, m0, m1, fault[8];
} status __attribute__((aligned(16)));
Job jobs[NJOB];
Result results[NJOB];

/* ---- the recording's stream: read past the cache into on-chip RAM between slices, so that it costs the CPU core nothing */
#define SB 16384
static uint8_t sb[SB] __attribute__((aligned(4)));
static const uint8_t *rp;
static uint32_t avail, src;			/* src: flash offset of the next byte to fetch */
static uint32_t excl;				/* cycles spent refilling inside a slice, not the core's */
static struct { CPUI386 *cpu; const ModHdr *m; } C;

static inline uint32_t cyc(void) { return m33_hw->dwt_cyccnt; }
static void RAMF(refill)(void)
{
	/* move the rest to the front keeping (address & 3) equal to the flash's, then fill by words */
	uint32_t al = (src - avail) & 3;
	uint8_t *d = sb + al;
	for (uint32_t i = 0; i < avail; i++) d[i] = rp[i];
	rp = d;
	uint8_t *w = d + avail;
	while (((uintptr_t)w & 3) && w < sb + SB) { *w++ = *(const volatile uint8_t *)(0x14000000 + src); src++; }
	while (w + 4 <= sb + SB) { *(uint32_t *)w = *(const volatile uint32_t *)(0x14000000 + src); w += 4; src += 4; }
	avail = w - d;
}
static void RAMF(refill_inside)(void)
{
	uint32_t t = cyc(), h = xip_ctrl_hw->ctr_hit, a = xip_ctrl_hw->ctr_acc;
	busctrl_hw->perfctr_en = 0;
	refill();
	xip_ctrl_hw->ctr_hit = 0; xip_ctrl_hw->ctr_acc = 0;
	(void)h; (void)a;			/* the few counts lost here do not matter (counters are summed per slice) */
	busctrl_hw->perfctr_en = 1;
	excl += cyc() - t;
}
static inline uint32_t get(uint32_t n)
{
	if (__builtin_expect(avail < n, 0)) refill_inside();
	uint32_t v = rp[0];
	if (n > 1) v |= rp[1] << 8;
	if (n > 2) v |= rp[2] << 16 | (uint32_t)rp[3] << 24;
	rp += n; avail -= n;
	return v;
}
static int RAMF(c_irq)(void *o) { return get(1); }
static u8 RAMF(c_r8)(void *o, int a) { return get(1); }
static u16 RAMF(c_r16)(void *o, int a) { return get(2); }
static u32 RAMF(c_r32)(void *o, int a) { return get(4); }
static u8 RAMF(c_m8)(void *o, uword a) { return get(1); }
static u16 RAMF(c_m16)(void *o, uword a) { return get(2); }
static u32 RAMF(c_m32)(void *o, uword a) { return get(4); }
static void RAMF(c_w8)(void *o, int a, u8 v) {}
static void RAMF(c_w16)(void *o, int a, u16 v) {}
static void RAMF(c_w32)(void *o, int a, u32 v) {}
static void RAMF(c_n8)(void *o, uword a, u8 v) {}
static void RAMF(c_n16)(void *o, uword a, u16 v) {}
static void RAMF(c_n32)(void *o, uword a, u32 v) {}
static int RAMF(c_is)(void *o, int a, uint8_t *b, int size, int count)
{
	int n = get(4);
	for (int left = n > 0 ? n * size : 0; left;) {
		if (!avail) refill_inside();
		int k = left < (int)avail ? left : (int)avail;
		for (int i = 0; i < k; i++) b[i] = rp[i];
		b += k; rp += k; avail -= k; left -= k;
	}
	return n;
}
static int RAMF(c_os)(void *o, int a, uint8_t *b, int size, int count) { return get(4); }
static bool RAMF(c_ms)(void *o, uword a, uint8_t *b, int len) { return true; }
static void set_cb(CPU_CB *cb)
{
	cb->pic_read_irq = c_irq; cb->io_read8 = c_r8; cb->io_read16 = c_r16; cb->io_read32 = c_r32;
	cb->io_write8 = c_w8; cb->io_write16 = c_w16; cb->io_write32 = c_w32; cb->io_read_string = c_is; cb->io_write_string = c_os;
	cb->iomem_read8 = c_m8; cb->iomem_read16 = c_m16; cb->iomem_read32 = c_m32;
	cb->iomem_write8 = c_n8; cb->iomem_write16 = c_n16; cb->iomem_write32 = c_n32; cb->iomem_write_string = c_ms;
}

static uint32_t RAMF(reg_hash)(void)
{
	CPUI386_State s; uint32_t h = 2166136261u;
	C.m->get_state(C.cpu, &s);
	for (int i = 0; i < 8; i++) h = (h ^ s.gpr[i]) * 16777619u;
	h = (h ^ s.ip) * 16777619u; return (h ^ s.flags) * 16777619u;
}
static uint32_t RAMF(mem_hash)(uint32_t h, const uint32_t *m, uint32_t words)
{
	for (uint32_t i = 0; i < words; i++) h = (h ^ m[i]) * 16777619u;
	return h;
}
static void RAMF(copy)(void *d, const void *s, uint32_t n)
{
	uint32_t *a = d; const uint32_t *b = s;
	for (n /= 4; n; n--) *a++ = *b++;
}
static void RAMF(perf_begin)(const Job *j)
{
	busctrl_hw->perfctr_en = 0;
	busctrl_hw->counter[0].sel = 0x3d;	/* cycles the two cache ports wait for a line: xip_main0/1_stall_downstream */
	busctrl_hw->counter[1].sel = 0x39;
	busctrl_hw->counter[2].sel = j->ev2 ? j->ev2 : 0x3f;	/* accesses */
	busctrl_hw->counter[3].sel = j->ev3 ? j->ev3 : 0x3b;
}

/* Slices from checkpoint a to b. r == NULL: not measured, except that the end is checked */
static int RAMF(run_slices)(Result *r, const Pak *p, const Cp *cp, uint32_t a, uint32_t b)
{
	const ModHdr *m = C.m; CPUI386 *cpu = C.cpu;
	uint32_t s = cp[a].slice, end = cp[b].slice, k = a;
	uint64_t c0 = 0, st0 = 0;
	src = (uint32_t)((const uint8_t *)p - (const uint8_t *)XIP_BASE) + p->stream + cp[a].off; avail = 0; refill();
	for (;; s++) {
		if (s == cp[k].slice) {
			if (reg_hash() != cp[k].reghash) { if (r) r->badcp = k; return -1; }
			if (r && k > a && k - 1 < 32) {
				uint64_t st = r->bus[0] + r->bus[1];
				r->seg_cyc[k - 1] = (r->cyc - c0) / 1000; c0 = r->cyc;
				r->seg_stall[k - 1] = (st - st0) / 1000; st0 = st;
			}
			k++;
			status.progress = k;
		}
		if (s >= end) break;
		status.slice = s; status.heartbeat++;
		if (avail < 8192) refill();
		uint32_t n = get(2);
		if (n & 0x8000) m->raise_irq(cpu);
		if (r) {
			excl = 0;
			for (int i = 0; i < 4; i++) busctrl_hw->counter[i].value = 0;
			xip_ctrl_hw->ctr_hit = 0; xip_ctrl_hw->ctr_acc = 0;
			busctrl_hw->perfctr_en = 1;
			uint32_t t = cyc();
			m->step(cpu, n & 0x7fff);
			t = cyc() - t;
			busctrl_hw->perfctr_en = 0;
			r->cyc += t - excl;
			r->hit += xip_ctrl_hw->ctr_hit; r->acc += xip_ctrl_hw->ctr_acc;
			for (int i = 0; i < 4; i++) r->bus[i] += busctrl_hw->counter[i].value;
			r->slices++;
		} else m->step(cpu, n & 0x7fff);
	}
	return 0;
}

static struct { uint32_t valid, rec, cp; uint8_t cpu[1024]; } snap;
static bool load_mod(uint32_t n)
{
	const ModHdr *m = n == 0xffffffffu ? (const ModHdr *)MOD_TEXT : (const ModHdr *)(MOD_FLASH + n * MOD_SLOT);
	if (m->magic == MOD_MAGIC + 1) {	/* a RAM module kept in flash: {magic + 1, length} then the image */
		const uint32_t *w = (const uint32_t *)m;
		copy((void *)MOD_TEXT, w + 2, w[1]);
		m = (const ModHdr *)MOD_TEXT;
	}
	if (m->magic != MOD_MAGIC) return false;
	if (m->hot_len) copy((void *)m->hot_vma, (const void *)m->hot_lma, m->hot_len);
	memset((void *)m->bss, 0, m->bss_end - m->bss);
	__dsb(); __isb();
	C.m = m;
	return true;
}
static void job_rec(const Job *j, Result *r)
{
	const Pak *p = (const Pak *)REC(j->rec);
	const Cp *cp = (const Cp *)(p + 1);
	void *state = (void *)(j->state ? j->state : STATE_DEF);
	CPU_CB *cb;
	bool have = snap.valid && snap.rec == j->rec && snap.cp == j->from && j->from;
	status.phase = 2;
	if (have) copy(GUEST, SNAP, p->memsize);
	else {
		const uint8_t *q = (const uint8_t *)(cp + p->ncp);
		for (uint32_t i = 0; i < p->memsize / 4; i++) ((uint32_t *)GUEST)[i] = 0;
		for (uint32_t i = 0; i < p->npages; i++, q += 4100) copy(GUEST + (*(const uint32_t *)q << 12), q + 4, 4096);
	}
	C.cpu = C.m->create(state, GUEST, p->memsize, &cb);
	set_cb(cb);
	if (have) C.m->restore(C.cpu, snap.cpu);
	else if (j->from) {
		status.phase = 3;
		if (run_slices(NULL, p, cp, 0, j->from)) { r->status = 0x80000001; r->badcp = status.progress; return; }
		if (C.m->sync) C.m->sync(C.cpu);
		copy(SNAP, GUEST, p->memsize);
		C.m->save(C.cpu, snap.cpu);
		snap.rec = j->rec; snap.cp = j->from; snap.valid = 1;
		C.m->restore(C.cpu, snap.cpu);
	}
	xip_cache_clean_all(); xip_cache_invalidate_all();
	status.phase = 4;
	perf_begin(j);
	uint32_t t = time_us_32();
	int bad = run_slices(r, p, cp, j->from, j->to);
	r->us = time_us_32() - t;
	r->insn = C.m->get_cycle(C.cpu) - cp[j->from].insn;
	if (C.m->sync) C.m->sync(C.cpu);
	if (C.m->stats) memcpy(r->stats, C.m->stats(C.cpu), 32);
	status.phase = 5;
	if (bad) { r->status = 0x80000002; return; }
	r->want = cp[j->to].memhash;
	r->hash = mem_hash(reg_hash(), (const uint32_t *)GUEST, p->memsize / 4);
	r->status = r->hash == r->want ? 2 : 0x80000003;
}

/* A small real-mode program: loads, an add, a store, a compare and branch, a call with stack traffic, walking 64 KB by `stride' */
static const uint8_t prog[] = {
	0xb8,0x00,0x10, 0x8e,0xd8, 0x8e,0xd0, 0xbc,0xf0,0xff, 0x31,0xf6,			/* ds = ss = 1000, sp = fff0, si = 0 */
	0x8b,0x04, 0x03,0x44,0x02, 0x89,0x44,0x04, 0x39,0xd8, 0x72,0x02, 0x89,0xc3, 0x50,	/* loop: ax = [si] + [si+2]; [si+4] = ax; max in bx */
	0xe8,0x0c,0x00, 0x58, 0x81,0xc6,0x06,0x01, 0x42, 0x75,0xe6, 0xeb,0xe4, 0x90,0x90,
	0x8b,0x0c, 0xd1,0xe1, 0x31,0xcf, 0xc3 };						/* cx = [si] * 2; di ^= cx */
static void RAMF(synth_loop)(Result *r)
{
	for (int s = 0; s < 5000; s++) {
		for (int i = 0; i < 4; i++) busctrl_hw->counter[i].value = 0;
		xip_ctrl_hw->ctr_hit = 0; xip_ctrl_hw->ctr_acc = 0;
		busctrl_hw->perfctr_en = 1;
		uint32_t t = cyc();
		C.m->step(C.cpu, 1024);
		t = cyc() - t;
		busctrl_hw->perfctr_en = 0;
		r->cyc += t; r->slices++; status.heartbeat++;
		r->hit += xip_ctrl_hw->ctr_hit; r->acc += xip_ctrl_hw->ctr_acc;
		for (int i = 0; i < 4; i++) r->bus[i] += busctrl_hw->counter[i].value;
	}
}
static void job_synth(const Job *j, Result *r)
{
	CPU_CB *cb; uint32_t size = 128 * 1024;
	char *g = (j->flags & F_GUEST_RAM) ? (char *)(FREE_RAM + 0x10000) : GUEST;
	for (uint32_t i = 0; i < size / 4; i++) ((uint32_t *)g)[i] = i * 2654435761u;
	memcpy(g + 0x1000, prog, sizeof prog);
	g[0x1021] = j->stride; g[0x1022] = j->stride >> 8;
	g[0xfff0] = 0xe9; g[0xfff1] = 0x0d; g[0xfff2] = 0x10;
	snap.valid = snap.valid && (j->flags & F_GUEST_RAM);
	C.cpu = C.m->create((void *)(j->state ? j->state : STATE_DEF), g, size, &cb);
	set_cb(cb);
	C.m->load_seg(C.cpu, 1, 0);
	xip_cache_clean_all(); xip_cache_invalidate_all();
	perf_begin(j);
	uint32_t t = time_us_32();
	synth_loop(r);
	r->us = time_us_32() - t;
	r->insn = C.m->get_cycle(C.cpu);
	r->hash = mem_hash(reg_hash(), (const uint32_t *)g, size / 4);
	r->status = 2;
}

void __attribute__((naked, used)) isr_hardfault(void)
{
	__asm__ volatile("mrs r0, msp\n ldr r1, =status\n add r1, #48\n ldr r2, [r0, #24]\n str r2, [r1, #0]\n ldr r2, [r0, #20]\n str r2, [r1, #4]\n"
			 "ldr r3, =0xe000ed28\n ldr r2, [r3]\n str r2, [r1, #8]\n ldr r2, [r3, #4]\n str r2, [r1, #12]\n ldr r2, [r3, #16]\n str r2, [r1, #16]\n"
			 "str lr, [r1, #20]\n mov r2, #1\n str r2, [r1, #24]\n 1: b 1b\n .ltorg\n");
}

#include "jobs.h"		/* the list that runs by itself after a flash */

int main(void)
{
	vreg_set_voltage(VREG_VOLTAGE_1_20);	/* as the Mac firmware: 300 MHz crashes at 1.10 V */
	sleep_ms(2);
	psram_prepare_flash_qmi_for_sys_clock(300000000u);
	set_sys_clock_khz(300000, true);
	size_t ps = psram_init(PS_CS);
	m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
	m33_hw->dwt_cyccnt = 0;
	m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
	uint32_t m1_def = qmi_hw->m[1].timing;
	status.sys_hz = clock_get_hz(clk_sys); status.vreg = vreg_get_voltage(); status.psram = ps;
	status.m0 = qmi_hw->m[0].timing; status.m1 = m1_def;
	memcpy(jobs, first_jobs, sizeof first_jobs);
	status.njobs = sizeof first_jobs / sizeof first_jobs[0];
	status.magic = 0x33383642;
	if (ps != 16u << 20) { status.phase = 0x80000000; for (;;) {} }
	for (;;) {
		while (status.done >= status.njobs) { status.phase = 0; status.heartbeat++; }
		uint32_t n = status.done;
		__dmb();
		Result *r = &results[n]; const Job *j = &jobs[n];
		memset(r, 0, sizeof *r);
		r->job = *j; r->status = 1;
		status.phase = 1;
		xip_cache_clean_all();
		qmi_hw->m[1].timing = r->m1 = j->m1_timing ? j->m1_timing : m1_def;
		uint32_t irq = save_and_disable_interrupts();
		if (!load_mod(j->mod)) r->status = 0x80000010;
		else {
			memcpy(r->name, C.m->name, 64);
			if (j->kind == J_REC) job_rec(j, r); else job_synth(j, r);
		}
		xip_cache_clean_all();
		qmi_hw->m[1].timing = m1_def;
		restore_interrupts(irq);
		__dmb();
		status.done = n + 1;
	}
}
