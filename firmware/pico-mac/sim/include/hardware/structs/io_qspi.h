/* Stand-in for hardware/structs/io_qspi.h (QSPI pad status). */
#ifndef _HARDWARE_STRUCTS_IOQSPI_H
#define _HARDWARE_STRUCTS_IOQSPI_H
#include "pico.h"
#include "hardware/address_mapped.h"
#include "hardware/regs/io_qspi.h"
typedef struct { io_ro_32 status; io_rw_32 ctrl; } ioqspi_status_ctrl_hw_t;
typedef struct { ioqspi_status_ctrl_hw_t io[6]; } io_qspi_hw_t;
#ifdef __cplusplus
extern "C" {
#endif
extern io_qspi_hw_t sim_ioqspi_regs;
#ifdef __cplusplus
}
#endif
#define ioqspi_hw SIM_HW_ACCESS(&sim_ioqspi_regs)
#endif
