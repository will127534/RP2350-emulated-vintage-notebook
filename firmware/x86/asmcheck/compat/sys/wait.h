#ifndef LX_WAIT_H
#define LX_WAIT_H
int waitpid(int pid, int *st, int opt);
int lx_wait(int *st);
#define wait lx_wait
#define WNOHANG 1
#endif
