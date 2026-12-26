/* mod.c: the CPU core as a separately linked module (mod.ld) with a table of entry points at its start, so that several
 * builds of the same core fit in one firmware, and new ones can be written into RAM through the debug probe. */
#include <stdio.h>
#include <stdlib.h>
#undef stderr
#define stderr NULL		/* cpu_abort and cpui386_delete must not pull in the C library's files and heap */
#define fprintf(...) ((void)0)
#define abort() __builtin_trap()
#define free(p) ((void)(p))
#include CORE_C			/* ../cpu/vnb386.c, or a changed copy */
#include "bench.h"

static u8 *state_at;
void *calloc(size_t n, size_t s) { memset(state_at, 0, n * s); return state_at; }
static CPUI386 *m_create(void *state, char *mem, uint32_t size, CPU_CB **cb) { state_at = state; return cpui386_new(3, mem, size, cb); }
#define KEEP_LEN offsetof(CPUI386, tlbs)
static uint32_t m_save(CPUI386 *cpu, void *to) { memcpy(to, cpu, KEEP_LEN); return KEEP_LEN; }
static void m_restore(CPUI386 *cpu, const void *from)
{
	memcpy(cpu, from, KEEP_LEN);
	set_cpl(cpu, cpu->cpl);
	tlb_flush(cpu);
}
#ifndef M_SYNC
#define M_SYNC NULL
#define M_STATS NULL
#endif
extern u32 hot_lma[], hot_vma[], hot_len[], bss_a[], bss_e[];
__attribute__((section(".hdr"), used)) const ModHdr hdr = {
	MOD_MAGIC, (u32)hot_lma, (u32)hot_vma, (u32)hot_len, (u32)bss_a, (u32)bss_e,
	m_create, cpui386_step, cpui386_raise_irq, cpui386_get_cycle, cpui386_get_state, cpui386_load_seg, cpui386_set_gpr,
	m_save, m_restore, M_SYNC, M_STATS, MOD_NAME
};
