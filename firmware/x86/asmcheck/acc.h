/* acc.h: what the lockstep sees of a core. acc.c is compiled once with each build's own vnb386.h, and all global names of the two
 * builds get a prefix (T_ trusted, C_ candidate), so that both fit into one program. */
#ifndef ACC_H
#define ACC_H
#include "i386.h"
enum { A_GPR = 0, A_EIP = 8, A_FL, A_SEG = 10 /* 8 x sel base limit attr */, A_CR0 = 42, A_CR2, A_CR3, A_DR = 45, A_GDTB = 53, A_GDTL, A_IDTB, A_IDTL,
       A_CPL, A_HALT, A_INTR, A_EXC, A_ERR, A_CYC, /* below: filled in by lock.c */ A_STREAM, A_IO, A_SAVED, A_N /* compared up to here */, A_LIMIT = A_N, A_ALL = A_N + 8 };
#define ACC(P)										\
	extern CPUI386 *P##cpui386_new(int, char *, int64_t, CPU_CB **);		\
	extern void P##cpui386_step(CPUI386 *, int);					\
	extern void P##cpui386_raise_irq(CPUI386 *);					\
	extern long P##cpui386_get_cycle(CPUI386 *);					\
	extern void P##acc_get(CPUI386 *, u32 *);					\
	extern const char *P##acc_check(CPUI386 *, CPU_CB *, void *);
#endif
