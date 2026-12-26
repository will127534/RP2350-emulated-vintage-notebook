/* Stand-in for hardware/structs/xip_ctrl.h. */
#ifndef _HARDWARE_STRUCTS_XIP_CTRL_H
#define _HARDWARE_STRUCTS_XIP_CTRL_H
#include "pico.h"
#include "hardware/address_mapped.h"
#include "hardware/regs/xip.h"
typedef struct { io_rw_32 ctrl; io_rw_32 stat; io_rw_32 ctr_hit; io_rw_32 ctr_acc; } xip_ctrl_hw_t;
#ifdef __cplusplus
extern "C" {
#endif
extern xip_ctrl_hw_t sim_xip_ctrl_regs;
#ifdef __cplusplus
}
#endif
#define xip_ctrl_hw SIM_HW_ACCESS(&sim_xip_ctrl_regs)
#endif
