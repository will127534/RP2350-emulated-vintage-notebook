#include_next <unistd.h>
unsigned lx_ualarm(unsigned us, unsigned iv);
unsigned lx_alarm(unsigned s);
#define ualarm lx_ualarm
#define alarm lx_alarm
