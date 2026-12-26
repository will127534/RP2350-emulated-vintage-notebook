/* steptime.c: linked with -Wl,--wrap=cpui386_step into any of the PC programs (see speed.sh): measures what is spent
 * inside cpui386_step alone and prints it at the end: time, and the host's own instruction and cycle counters (they do
 * not depend on what else the machine is doing). aarch64 Linux only. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <linux/perf_event.h>
#include <signal.h>
#include <ucontext.h>
#include <sys/time.h>
#include "i386.h"
void __real_cpui386_step(CPUI386 *cpu, int n);
static uint64_t ticks, freq, insns, cycles;
static CPUI386 *last;
static int fd = -1;
static inline uint64_t now(void) { uint64_t v; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v)); return v; }
static int counter(int what, int group)
{
	struct perf_event_attr a;
	memset(&a, 0, sizeof a);
	a.type = PERF_TYPE_HARDWARE;
	a.size = sizeof a;
	a.config = what;
	a.exclude_kernel = a.exclude_hv = 1;
	a.read_format = PERF_FORMAT_GROUP;
	return syscall(SYS_perf_event_open, &a, 0, -1, group, 0);
}
static void sample(uint64_t *i, uint64_t *c)
{
	uint64_t b[3] = { 0, 0, 0 };
	if (fd >= 0 && read(fd, b, sizeof b) < 0) fd = -1;
	*i = b[1]; *c = b[2];
}
/* PROF=file: a sample of the program counter every millisecond, one hex address a line (see prof.py) */
static FILE *prof;
static uint32_t pcs[400000];
static volatile int npc;
static void tick(int sig, siginfo_t *si, void *uc)
{
	(void)sig; (void)si;
	if (npc < 400000) pcs[npc++] = (uint32_t)((ucontext_t *)uc)->uc_mcontext.pc;
}
static void prof_start(void)
{
	const char *n = getenv("PROF");
	if (!n || !(prof = fopen(n, "w"))) return;
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = tick;
	sa.sa_flags = SA_SIGINFO | SA_RESTART;
	sigaction(SIGPROF, &sa, NULL);
	struct itimerval it = { { 0, 1000 }, { 0, 1000 } };
	setitimer(ITIMER_PROF, &it, NULL);
}
static void report(void)
{
	if (prof) { for (int i = 0; i < npc; i++) fprintf(prof, "%x\n", pcs[i]); fclose(prof); }
	double s = (double)ticks / freq, n = (double)cpui386_get_cycle(last);
	fprintf(stderr, "steptime: %.0f instructions, %.3f s in the CPU = %.1f million a second", n, s, n / s / 1e6);
	if (fd >= 0) fprintf(stderr, "; host instructions %.2f, cycles %.2f for each", insns / n, cycles / n);
	fprintf(stderr, "\n");
}
void __wrap_cpui386_step(CPUI386 *cpu, int n)
{
	uint64_t i0, c0, i1, c1;
	if (!freq) {
		__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
		last = cpu;
		fd = counter(PERF_COUNT_HW_INSTRUCTIONS, -1);
		if (fd >= 0) counter(PERF_COUNT_HW_CPU_CYCLES, fd);
		atexit(report);
		prof_start();
	}
	sample(&i0, &c0);
	uint64_t t = now();
	__real_cpui386_step(cpu, n);
	ticks += now() - t;
	sample(&i1, &c1);
	insns += i1 - i0;
	cycles += c1 - c0;
}
