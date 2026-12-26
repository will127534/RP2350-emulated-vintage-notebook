/* Linux's signal numbers and structures instead of newlib's */
#ifndef LX_SIGNAL_H
#define LX_SIGNAL_H
#include <sys/types.h>
#define SIGILL 4
#define SIGTRAP 5
#define SIGABRT 6
#define SIGBUS 7
#define SIGFPE 8
#define SIGKILL 9
#define SIGSEGV 11
#define SIGALRM 14
#define SA_ONSTACK 0x08000000
#define SA_NODEFER 0x40000000
struct lx_sigaction { void (*sa_handler)(int); unsigned long sa_flags; };
typedef struct { void *ss_sp; int ss_flags; size_t ss_size; } lx_stack_t;
int lx_sigaction(int s, const struct lx_sigaction *n, void *old);
int lx_sigaltstack(const lx_stack_t *n, void *old);
#ifndef LX_NO_NAMES
#define sigaction lx_sigaction
#define sigaltstack lx_sigaltstack
#define stack_t lx_stack_t
#endif
#endif
