/* Stand-in for hardware/irq.h. Handlers run on the core that enabled the IRQ, at its next simulator call. */
#ifndef _HARDWARE_IRQ_H
#define _HARDWARE_IRQ_H

#include "pico.h"
#include "hardware/regs/intctrl.h"

typedef void (*irq_handler_t)(void);

#ifdef __cplusplus
extern "C" {
#endif
void irq_set_exclusive_handler(uint num, irq_handler_t handler);
void irq_add_shared_handler(uint num, irq_handler_t handler, uint8_t order_priority);
void irq_remove_handler(uint num, irq_handler_t handler);
irq_handler_t irq_get_exclusive_handler(uint num);
void irq_set_enabled(uint num, bool enabled);
bool irq_is_enabled(uint num);
void irq_set_priority(uint num, uint8_t hardware_priority);
void irq_set_pending(uint num);
void irq_clear(uint num);
#ifdef __cplusplus
}
#endif
#define PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY 0x80
#define PICO_DEFAULT_IRQ_PRIORITY 0x80
#endif
