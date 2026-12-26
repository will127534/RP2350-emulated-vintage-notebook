#include_next <sys/time.h>
#ifndef LX_TIME_H
#define LX_TIME_H
struct lx_itimerval { struct { long tv_sec, tv_usec; } it_interval, it_value; };
int lx_setitimer(int which, const struct lx_itimerval *v, void *old);
#define itimerval lx_itimerval
#define setitimer lx_setitimer
#ifndef ITIMER_REAL
#define ITIMER_REAL 0
#endif
#endif
