/* Stand-in for hardware/address_mapped.h: the set/clear/xor aliases become plain read-modify-writes on host
 * memory (the real ones write to alias addresses that do not exist on the PC). */
#ifndef _HARDWARE_ADDRESS_MAPPED_H
#define _HARDWARE_ADDRESS_MAPPED_H
#include "pico.h"
#include "hardware/regs/addressmap.h"
static inline void hw_set_bits(io_rw_32 *addr, uint32_t mask) { sim_hw_access(); *addr |= mask; }
static inline void hw_clear_bits(io_rw_32 *addr, uint32_t mask) { sim_hw_access(); *addr &= ~mask; }
static inline void hw_xor_bits(io_rw_32 *addr, uint32_t mask) { sim_hw_access(); *addr ^= mask; }
static inline void hw_write_masked(io_rw_32 *addr, uint32_t values, uint32_t write_mask)
{ sim_hw_access(); *addr = (*addr & ~write_mask) | (values & write_mask); }
#endif
