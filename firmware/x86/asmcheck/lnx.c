/* lnx.c: start-up, newlib's hooks and the POSIX functions that the test programs use. See lnx.h */
#include "lnx.h"
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include "compat/signal.h"
#include "compat/sys/wait.h"
#include "compat/sys/time.h"

int main(int, char **);
void start_c(long *sp) { int r = main(sp[0], (char **)(sp + 1)); fflush(stdout); fflush(stderr); quit(r); }
__asm__(".thumb\n.syntax unified\n.global _start\n.thumb_func\n_start:\n mov r0, sp\n mov r4, sp\n bic r4, r4, #7\n mov sp, r4\n bl start_c\n");
void quit(int c) { for (;;) sys(SYS_exit_group, c, 0, 0, 0, 0, 0); }
static long ret(long r) { if (r < 0 && r > -4096) { errno = -r; return -1; } return r; }

int _write(int fd, const char *b, int n) { return ret(sys(SYS_write, fd, (long)b, n, 0, 0, 0)); }
int _read(int fd, char *b, int n) { return ret(sys(SYS_read, fd, (long)b, n, 0, 0, 0)); }
int _open(const char *f, int fl, int mode)
{
	return ret(sys(SYS_open, (long)f, (fl & 3) | (fl & 0x200 ? 0100 : 0) | (fl & 0x400 ? 01000 : 0) | (fl & 8 ? 02000 : 0), 0666, 0, 0, 0));
}
int _close(int f) { return ret(sys(SYS_close, f, 0, 0, 0, 0, 0)); }
int _lseek(int f, int o, int w) { return ret(sys(SYS_lseek, f, o, w, 0, 0, 0)); }
int _unlink(const char *f) { return ret(sys(SYS_unlink, (long)f, 0, 0, 0, 0, 0)); }
int _isatty(int f) { return 0; }
int _getpid(void) { return sys(SYS_getpid, 0, 0, 0, 0, 0, 0); }
int _kill(int p, int s) { return ret(sys(SYS_kill, p, s, 0, 0, 0, 0)); }
int _fork(void) { return ret(sys(SYS_fork, 0, 0, 0, 0, 0, 0)); }
void _exit(int r) { quit(r); }
int _wait(int *st) { return lx_wait(st); }
int _execve(const char *f, char **a, char **e) { errno = ENOSYS; return -1; }
#include <stdlib.h>
ssize_t getdelim(char **line, size_t *cap, int d, FILE *f)	/* the library has none */
{
	size_t n = 0;
	int c;
	while ((c = getc(f)) != EOF) {
		if (n + 2 > *cap) { *cap = *cap ? *cap * 2 : 256; *line = realloc(*line, *cap); }
		(*line)[n++] = c;
		if (c == d) break;
	}
	if (n) (*line)[n] = 0;
	return n ? (ssize_t)n : -1;
}
#include <sys/stat.h>
int _fstat(int f, struct stat *s)	/* only the size */
{
	memset(s, 0, sizeof *s);
	s->st_mode = S_IFREG;
	long at = sys(SYS_lseek, f, 0, 1, 0, 0, 0), len = sys(SYS_lseek, f, 0, 2, 0, 0, 0);
	if (at < 0) { s->st_mode = S_IFIFO; return 0; }
	sys(SYS_lseek, f, at, 0, 0, 0, 0);
	s->st_size = len;
	return 0;
}
#ifndef HEAP
#define HEAP (48 << 20)
#endif
void *_sbrk(int n)
{
	static char heap[HEAP] __attribute__((aligned(16)));
	static int at;
	void *p = heap + at;
	if (at + n > (int)sizeof heap) { errno = ENOMEM; return (void *)-1; }
	at += n;
	return p;
}

void *mmap(void *a, size_t n, int prot, int flags, int fd, long off) { return (void *)ret(sys(SYS_mmap2, (long)a, n, prot, flags, fd, off >> 12)); }
int munmap(void *a, size_t n) { return ret(sys(SYS_munmap, (long)a, n, 0, 0, 0, 0)); }
int mprotect(void *a, size_t n, int prot) { return ret(sys(SYS_mprotect, (long)a, n, prot, 0, 0, 0)); }
int waitpid(int pid, int *st, int opt) { return ret(sys(SYS_wait4, pid, (long)st, opt, 0, 0, 0)); }
int lx_wait(int *st) { return waitpid(-1, st, 0); }
int lx_sigaction(int s, const struct lx_sigaction *n, void *old)
{
	struct { void *h; unsigned long fl; void *rest; uint32_t mask[2]; } k = { (void *)n->sa_handler, n->sa_flags, 0, { 0, 0 } };
	return ret(sys(SYS_rt_sigaction, s, (long)&k, 0, 8, 0, 0));
}
int lx_sigaltstack(const lx_stack_t *n, void *old) { return ret(sys(SYS_sigaltstack, (long)n, (long)old, 0, 0, 0, 0)); }
int lx_setitimer(int which, const struct lx_itimerval *v, void *old) { return ret(sys(SYS_setitimer, which, (long)v, (long)old, 0, 0, 0)); }
void watchdog(int ms) { struct lx_itimerval v = { { 0, 0 }, { ms / 1000, ms % 1000 * 1000 } }; lx_setitimer(0, &v, 0); }
unsigned lx_ualarm(unsigned us, unsigned iv) { watchdog((us + 999) / 1000); return 0; }
unsigned lx_alarm(unsigned s) { watchdog(s * 1000); return 0; }
double seconds(void) { long t[2]; sys(SYS_clock_gettime, 1, (long)t, 0, 0, 0, 0); return t[0] + t[1] * 1e-9; }
void nap(int us) { long t[2] = { 0, us * 1000 }; sys(SYS_nanosleep, (long)t, 0, 0, 0, 0, 0); }
int counter_open(int what, int group)
{
	uint32_t a[28];			/* struct perf_event_attr, 112 bytes: type 0 (hardware) */
	memset(a, 0, sizeof a);
	a[1] = sizeof a;
	a[2] = what;
	a[8] = 8;			/* read_format: group */
	a[10] = 1 << 5 | 1 << 6;	/* exclude_kernel, exclude_hv */
	return sys(SYS_perf_event_open, (long)a, 0, -1, group, 0, 0);
}
