/* The opcode handlers plus the packed dispatch tables (gen_dispatch.py), in one unit because the handlers are static. */
#include "m68kops.c"
#if M68K_PACKED_DISPATCH
#include <stdint.h>
#include "m68kdispatch.h"
#endif
