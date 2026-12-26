/* lnx.h: 32-bit ARM Linux system calls for Cortex-M33 programs that run on the Pi's 64-bit kernel (functions in lnx.c).
 * Grown from ../cpu/bare.h. The C library is newlib, whose own numbers for signals and flags differ from Linux's. */
#ifndef LNX_H
#define LNX_H
#include <stdint.h>
#include <stddef.h>
static inline long sys(long n, long a, long b, long c, long d, long e, long f)
{
	register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c, r3 __asm__("r3") = d,
		r4 __asm__("r4") = e, r5 __asm__("r5") = f;
	__asm__ volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5) : "memory", "cc");
	return r0;
}
enum { SYS_read = 3, SYS_write = 4, SYS_open = 5, SYS_close = 6, SYS_unlink = 10, SYS_lseek = 19, SYS_getpid = 20, SYS_kill = 37, SYS_pipe = 42, SYS_dup2 = 63,
	SYS_munmap = 91, SYS_setitimer = 104, SYS_wait4 = 114, SYS_fork = 2, SYS_mprotect = 125, SYS_nanosleep = 162, SYS_rt_sigaction = 174,
	SYS_sigaltstack = 186, SYS_mmap2 = 192, SYS_exit_group = 248, SYS_clock_gettime = 263, SYS_perf_event_open = 364 };
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_ANONYMOUS 0x20
#define MAP_POPULATE 0x8000
#define MAP_FAILED ((void *)-1)
void *mmap(void *a, size_t n, int prot, int flags, int fd, long off);
int munmap(void *a, size_t n);
int mprotect(void *a, size_t n, int prot);
void quit(int code) __attribute__((noreturn));	/* at once, nothing flushed */
double seconds(void);				/* monotonic clock */
void nap(int us);
void watchdog(int ms);				/* SIGALRM after ms; 0: off */
int counter_open(int what, int group);		/* perf_event_open: hardware counter `what' (0 cycles, 1 instructions), user mode only */
#endif
