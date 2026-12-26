/* Stand-in for pico/sync.h: critical sections and mutexes on host primitives. */
#ifndef _PICO_SYNC_H
#define _PICO_SYNC_H

#include "pico.h"
#include "hardware/sync.h"
#include "pico/time.h"

typedef struct { spin_lock_t lock; uint32_t save; } critical_section_t;
typedef struct { volatile int owner; volatile uint32_t lock; } mutex_t;

#ifdef __cplusplus
extern "C" {
#endif
void critical_section_init(critical_section_t *cs);
void critical_section_init_with_lock_num(critical_section_t *cs, uint lock_num);
void critical_section_enter_blocking(critical_section_t *cs);
void critical_section_exit(critical_section_t *cs);
void critical_section_deinit(critical_section_t *cs);
void mutex_init(mutex_t *m);
void mutex_enter_blocking(mutex_t *m);
bool mutex_try_enter(mutex_t *m, uint32_t *owner_out);
bool mutex_try_enter_block_until(mutex_t *m, absolute_time_t until);
void mutex_exit(mutex_t *m);
#ifdef __cplusplus
}
#endif
#endif
