/* Stand-in for hardware/sync.h: per-core interrupt masking for the simulator's IRQ delivery, host spin locks. */
#ifndef _HARDWARE_SYNC_H
#define _HARDWARE_SYNC_H

#include "pico.h"

typedef volatile uint32_t spin_lock_t;

#ifdef __cplusplus
extern "C" {
#endif
uint32_t save_and_disable_interrupts(void);
void restore_interrupts(uint32_t status);
static inline void restore_interrupts_from_disabled(uint32_t status) { restore_interrupts(status); }
static inline void __sev(void) { __sync_synchronize(); }
static inline void __wfe(void) { tight_loop_contents(); }
static inline void __wfi(void) { tight_loop_contents(); }
static inline void __nop(void) { __asm__ volatile ("nop"); }
spin_lock_t *spin_lock_instance(uint lock_num);
uint spin_lock_claim_unused(bool required);
static inline uint spin_lock_get_num(spin_lock_t *lock) { (void)lock; return 0; }
void spin_lock_unsafe_blocking(spin_lock_t *lock);
void spin_unlock_unsafe(spin_lock_t *lock);
uint32_t spin_lock_blocking(spin_lock_t *lock);
void spin_unlock(spin_lock_t *lock, uint32_t saved_irq);
static inline void spin_lock_init(spin_lock_t *lock) { *lock = 0; }
#ifdef __cplusplus
}
#endif
#endif
