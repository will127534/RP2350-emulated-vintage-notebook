/* bare.h: just enough of a C environment for replay.c as a freestanding 32-bit ARM Linux program made of Cortex-M33 code */
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
static inline long sys(long n, long a, long b, long c, long d, long e, long f)
{
	register long r7 __asm__("r7") = n, r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c, r3 __asm__("r3") = d,
		r4 __asm__("r4") = e, r5 __asm__("r5") = f;
	__asm__ volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5) : "memory", "cc");
	return r0;
}
int main(int, char **);
void start_c(long *sp) { fflush(stdout); int r = main(sp[0], (char **)(sp + 1)); fflush(stdout); sys(248, r, 0, 0, 0, 0, 0); for (;;) {} }
__asm__(".thumb\n.syntax unified\n.global _start\n.thumb_func\n_start:\n mov r0, sp\n mov r4, sp\n bic r4, r4, #7\n mov sp, r4\n bl start_c\n");
/* newlib's hooks */
int _write(int fd, const char *b, int n) { return sys(4, fd, (long)b, n, 0, 0, 0); }
int _read(int fd, char *b, int n) { return sys(3, fd, (long)b, n, 0, 0, 0); }
void *_sbrk(int n) { static char heap[1 << 16]; static int at; void *p = heap + at; if (at + n > (int)sizeof heap) { errno = ENOMEM; return (void *)-1; } at += n; return p; }
int _close(int f) { (void)f; return 0; }
int _lseek(int f, int o, int w) { (void)f; (void)o; (void)w; return 0; }
struct stat;
int _fstat(int f, struct stat *s) { (void)f; (void)s; return -1; }
int _isatty(int f) { (void)f; return 1; }
int _getpid(void) { return 1; }
int _kill(int p, int s) { (void)p; (void)s; return -1; }
void _exit(int r) { sys(248, r, 0, 0, 0, 0, 0); for (;;) {} }

static void *map(size_t n, int fd) { return (void *)sys(192, 0, n, 3, fd < 0 ? 0x22 : 2, fd, 0); }
static void *big(size_t n) { return map(n, -1); }
static void *map_file(const char *n)
{
	int fd = sys(5, (long)n, 0, 0, 0, 0, 0);
	long len = sys(19, fd, 0, 2, 0, 0, 0);
	return map(len, fd);
}
static int cfd = -1;
static void counters_start(void)
{
	for (int i = 0; i < 2; i++) {
		uint32_t a[28];			/* struct perf_event_attr, 112 bytes */
		memset(a, 0, sizeof a);
		a[1] = sizeof a;		/* type 0 (hardware), size */
		a[2] = i ? 0 : 1;		/* config: cycles, instructions */
		a[8] = 8;			/* read_format: group */
		a[10] = 1 << 5 | 1 << 6;	/* exclude_kernel, exclude_hv */
		int fd = sys(364, (long)a, 0, -1, i ? cfd : -1, 0, 0);
		if (!i) cfd = fd;
	}
}
static void counters(uint64_t *v)
{
	uint64_t b[3] = { 0, 0, 0 };
	if (cfd >= 0) _read(cfd, (char *)b, sizeof b);
	v[0] = b[1]; v[1] = b[2];
}
