#include_next <setjmp.h>
/* handlers run with SA_NODEFER, so no signal mask has to be kept */
#ifndef sigsetjmp
#define sigjmp_buf jmp_buf
#define sigsetjmp(b, s) setjmp(b)
#define siglongjmp(b, v) longjmp(b, v)
#endif
