/* put in front of ../../../pc/pcbench.c (gcc -include): its machine gets the simulated USB port */
#ifndef HOOK_H
#define HOOK_H
#include "vnbpc.h"
void sim_pc_init(pc_config *cfg);
uint32_t sim_pc_run(int n);
#ifndef SIM_C
#define pc_init(c) sim_pc_init(c)
#define pc_run(n) sim_pc_run(n)
#endif
#endif
