/* Stand-in for hardware/structs/qmi.h. The QMI direct-mode interface is modelled in sim/hal/sim_periph.c
 * (PSRAM / flash ID responses from the board's memory parts); sim_hw_access() runs the model. */
#ifndef _HARDWARE_STRUCTS_QMI_H
#define _HARDWARE_STRUCTS_QMI_H
#include "pico.h"
#include "hardware/address_mapped.h"
#include "hardware/regs/qmi.h"
typedef struct {
        io_rw_32 timing;
        io_rw_32 rfmt;
        io_rw_32 rcmd;
        io_rw_32 wfmt;
        io_rw_32 wcmd;
} qmi_mem_hw_t;
typedef struct {
        io_rw_32 direct_csr;
        io_wo_32 direct_tx;
        io_ro_32 direct_rx;
        qmi_mem_hw_t m[2];
        io_rw_32 atrans[8];
} qmi_hw_t;
#ifdef __cplusplus
extern "C" {
#endif
extern qmi_hw_t sim_qmi_regs;
#ifdef __cplusplus
}
#endif
#define qmi_hw SIM_HW_ACCESS(&sim_qmi_regs)
#endif
