#include_next <time.h>
#ifndef LX_CLOCK_H
#define LX_CLOCK_H
#include "lnx.h"
#undef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 1
#define clock_gettime(c, t) sys(403, c, (long)(t), 0, 0, 0, 0)	/* clock_gettime64: newlib's time_t has 64 bits */
#endif
