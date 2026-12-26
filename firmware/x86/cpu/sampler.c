/* sampler.c: sampler <out> <program> <args...> : run a program and note its program counter about every 0.3 ms (ptrace; also for
 * 32-bit programs, which SIGPROF code in the program itself could not do without a C library). One hex address a line. Pi only. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <signal.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/uio.h>
#include <elf.h>
int main(int argc, char **argv)
{
	(void)argc;
	FILE *f = fopen(argv[1], "w");
	pid_t p = fork();
	if (!p) { ptrace(PTRACE_TRACEME, 0, 0, 0); execv(argv[2], argv + 2); _exit(1); }
	int st;
	waitpid(p, &st, 0);
	for (;;) {
		ptrace(PTRACE_CONT, p, 0, 0);
		usleep(300);
		kill(p, SIGSTOP);
		if (waitpid(p, &st, 0) < 0 || WIFEXITED(st) || WIFSIGNALED(st)) break;
		uint64_t r[34];
		struct iovec v = { r, sizeof r };
		if (ptrace(PTRACE_GETREGSET, p, NT_PRSTATUS, &v)) break;
		fprintf(f, "%x\n", v.iov_len == 18 * 4 ? ((uint32_t *)r)[15] : (uint32_t)r[32]);
	}
	fclose(f);
	return 0;
}
