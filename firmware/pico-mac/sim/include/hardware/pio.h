/*
 * Stand-in for hardware/pio.h (Pico SDK 2.3.0 API, RP2350B: 3 PIO blocks, PIO version 1, GPIO base 0/16) on the
 * virtual board. The state machines are emulated in sim/hal/sim_pio.c.
 *
 * - pio_sm_config and the sm_config_* helpers are the SDK's (same register encodings, including the pinhi field
 *   that records which 16-pin range each configured pin is in), so pioasm-generated headers compile unchanged.
 * - Everything that touches the hardware (pio_sm_*, pio_add_program, claims, ...) is a real function that acts on
 *   the emulator. Direct writes to the pio_hw_t registers are NOT seen by the emulator.
 * - Pin numbers passed to pio_sm_* / sm_config_* are absolute GPIO numbers, converted relative to the block's
 *   GPIO base like the SDK does with PICO_PIO_USE_GPIO_BASE=1.
 */
#ifndef _HARDWARE_PIO_H
#define _HARDWARE_PIO_H

#include "pico.h"
#include "hardware/gpio.h"
#include "hardware/structs/pio.h"
#include "hardware/pio_instructions.h"
#include "hardware/regs/dreq.h"
#include "hardware/regs/intctrl.h"

#ifndef PICO_OK
#define PICO_OK 0
#endif
#ifndef PICO_ERROR_GENERIC
#define PICO_ERROR_GENERIC -1
#endif
#ifndef PICO_ERROR_INVALID_ARG
#define PICO_ERROR_INVALID_ARG -5
#endif
#ifndef PICO_ERROR_INSUFFICIENT_RESOURCES
#define PICO_ERROR_INSUFFICIENT_RESOURCES -9
#endif
#ifndef PICO_ERROR_BAD_ALIGNMENT
#define PICO_ERROR_BAD_ALIGNMENT -11
#endif
#ifndef PICO_ERROR_INVALID_STATE
#define PICO_ERROR_INVALID_STATE -12
#endif
#ifndef PICO_ERROR_VERSION_MISMATCH
#define PICO_ERROR_VERSION_MISMATCH -20
#endif

#ifndef PICO_PIO_USE_GPIO_BASE
#define PICO_PIO_USE_GPIO_BASE ((NUM_BANK0_GPIOS) > 32)
#endif

#ifndef PIO_INSTRUCTION_COUNT
#define PIO_INSTRUCTION_COUNT 32u
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum pio_fifo_join {
        PIO_FIFO_JOIN_NONE = 0,
        PIO_FIFO_JOIN_TX = 1,
        PIO_FIFO_JOIN_RX = 2,
        PIO_FIFO_JOIN_TXGET = 4,
        PIO_FIFO_JOIN_TXPUT = 8,
        PIO_FIFO_JOIN_PUTGET = 12,
};

enum pio_mov_status_type {
        STATUS_TX_LESSTHAN = 0,
        STATUS_RX_LESSTHAN = 1,
        STATUS_IRQ_SET = 2
};

typedef pio_hw_t *PIO;

#define pio0 pio0_hw
#define pio1 pio1_hw
#define pio2 pio2_hw

#define PIO_NUM(pio) ((uint)((pio) - sim_pio_hw))
#define PIO_INSTANCE(instance) (&sim_pio_hw[(instance)])
#define PIO_IS_INSTANCE(pio) ((pio) == pio0 || (pio) == pio1 || (pio) == pio2)
#define PIO_FUNCSEL_NUM(pio, gpio) ((gpio_function_t)(GPIO_FUNC_PIO0 + PIO_NUM(pio)))
#define PIO_DREQ_NUM(pio, sm, is_tx) (DREQ_PIO0_TX0 + (sm) + (((is_tx) ? 0 : NUM_PIO_STATE_MACHINES) + \
                                      PIO_NUM(pio) * (DREQ_PIO1_TX0 - DREQ_PIO0_TX0)))
#define PIO_IRQ_NUM(pio, irqn) (PIO0_IRQ_0 + NUM_PIO_IRQS * PIO_NUM(pio) + (irqn))

typedef enum pio_interrupt_source {
        pis_interrupt0 = PIO_INTR_SM0_LSB,
        pis_interrupt1 = PIO_INTR_SM1_LSB,
        pis_interrupt2 = PIO_INTR_SM2_LSB,
        pis_interrupt3 = PIO_INTR_SM3_LSB,
        pis_interrupt4 = PIO_INTR_SM4_LSB,
        pis_interrupt5 = PIO_INTR_SM5_LSB,
        pis_interrupt6 = PIO_INTR_SM6_LSB,
        pis_interrupt7 = PIO_INTR_SM7_LSB,
        pis_sm0_tx_fifo_not_full = PIO_INTR_SM0_TXNFULL_LSB,
        pis_sm1_tx_fifo_not_full = PIO_INTR_SM1_TXNFULL_LSB,
        pis_sm2_tx_fifo_not_full = PIO_INTR_SM2_TXNFULL_LSB,
        pis_sm3_tx_fifo_not_full = PIO_INTR_SM3_TXNFULL_LSB,
        pis_sm0_rx_fifo_not_empty = PIO_INTR_SM0_RXNEMPTY_LSB,
        pis_sm1_rx_fifo_not_empty = PIO_INTR_SM1_RXNEMPTY_LSB,
        pis_sm2_rx_fifo_not_empty = PIO_INTR_SM2_RXNEMPTY_LSB,
        pis_sm3_rx_fifo_not_empty = PIO_INTR_SM3_RXNEMPTY_LSB,
} pio_interrupt_source_t;

/* ------------------------------------------------------------------------------------------ sm_config (SDK) */
typedef struct {
        uint32_t clkdiv;
        uint32_t execctrl;
        uint32_t shiftctrl;
        uint32_t pinctrl;
        /* each 5-bit pin field: 0b11111 = not specified, else the 16-pin range (pin >> 4) */
        uint32_t pinhi;
} pio_sm_config;

#define PINHI_ALL_PINCTRL_LSBS ((1u << PIO_SM0_PINCTRL_IN_BASE_LSB) | (1u << PIO_SM0_PINCTRL_OUT_BASE_LSB) | \
                                (1u << PIO_SM0_PINCTRL_SET_BASE_LSB) | (1u << PIO_SM0_PINCTRL_SIDESET_BASE_LSB))
#define PINHI_EXECCTRL_LSB 20
#define PINHI_ALL_PIN_LSBS ((1u << PINHI_EXECCTRL_LSB) | PINHI_ALL_PINCTRL_LSBS)

static inline uint32_t _sim_pio_bool_to_bit(bool b) { return b ? 1u : 0u; }

static inline void check_pio_pin_param(uint pin)
{
        invalid_params_if(HARDWARE_PIO, pin >= ((NUM_BANK0_GPIOS + 15u) & ~15u));
}

static inline void sm_config_set_out_pin_base(pio_sm_config *c, uint out_base)
{
        check_pio_pin_param(out_base);
        c->pinctrl = (c->pinctrl & ~PIO_SM0_PINCTRL_OUT_BASE_BITS) | ((out_base & 31) << PIO_SM0_PINCTRL_OUT_BASE_LSB);
        c->pinhi = (c->pinhi & ~(31u << PIO_SM0_PINCTRL_OUT_BASE_LSB)) | ((out_base >> 4) << PIO_SM0_PINCTRL_OUT_BASE_LSB);
}
static inline void sm_config_set_out_pin_count(pio_sm_config *c, uint out_count)
{
        valid_params_if(HARDWARE_PIO, out_count <= 32);
        c->pinctrl = (c->pinctrl & ~PIO_SM0_PINCTRL_OUT_COUNT_BITS) | (out_count << PIO_SM0_PINCTRL_OUT_COUNT_LSB);
}
static inline void sm_config_set_out_pins(pio_sm_config *c, uint out_base, uint out_count)
{
        sm_config_set_out_pin_base(c, out_base);
        sm_config_set_out_pin_count(c, out_count);
}
static inline void sm_config_set_set_pin_base(pio_sm_config *c, uint set_base)
{
        check_pio_pin_param(set_base);
        c->pinctrl = (c->pinctrl & ~PIO_SM0_PINCTRL_SET_BASE_BITS) | ((set_base & 31) << PIO_SM0_PINCTRL_SET_BASE_LSB);
        c->pinhi = (c->pinhi & ~(31u << PIO_SM0_PINCTRL_SET_BASE_LSB)) | ((set_base >> 4) << PIO_SM0_PINCTRL_SET_BASE_LSB);
}
static inline void sm_config_set_set_pin_count(pio_sm_config *c, uint set_count)
{
        valid_params_if(HARDWARE_PIO, set_count <= 5);
        c->pinctrl = (c->pinctrl & ~PIO_SM0_PINCTRL_SET_COUNT_BITS) | (set_count << PIO_SM0_PINCTRL_SET_COUNT_LSB);
}
static inline void sm_config_set_set_pins(pio_sm_config *c, uint set_base, uint set_count)
{
        sm_config_set_set_pin_base(c, set_base);
        sm_config_set_set_pin_count(c, set_count);
}
static inline void sm_config_set_in_pin_base(pio_sm_config *c, uint in_base)
{
        check_pio_pin_param(in_base);
        c->pinctrl = (c->pinctrl & ~PIO_SM0_PINCTRL_IN_BASE_BITS) | ((in_base & 31) << PIO_SM0_PINCTRL_IN_BASE_LSB);
        c->pinhi = (c->pinhi & ~(31u << PIO_SM0_PINCTRL_IN_BASE_LSB)) | ((in_base >> 4) << PIO_SM0_PINCTRL_IN_BASE_LSB);
}
static inline void sm_config_set_in_pins(pio_sm_config *c, uint in_base) { sm_config_set_in_pin_base(c, in_base); }
static inline void sm_config_set_in_pin_count(pio_sm_config *c, uint in_count)
{
        valid_params_if(HARDWARE_PIO, in_count && in_count <= 32);
        c->shiftctrl = (c->shiftctrl & ~PIO_SM0_SHIFTCTRL_IN_COUNT_BITS) |
                       ((in_count & 0x1fu) << PIO_SM0_SHIFTCTRL_IN_COUNT_LSB);
}
static inline void sm_config_set_sideset_pin_base(pio_sm_config *c, uint sideset_base)
{
        check_pio_pin_param(sideset_base);
        c->pinctrl = (c->pinctrl & ~PIO_SM0_PINCTRL_SIDESET_BASE_BITS) |
                     ((sideset_base & 31) << PIO_SM0_PINCTRL_SIDESET_BASE_LSB);
        c->pinhi = (c->pinhi & ~(31u << PIO_SM0_PINCTRL_SIDESET_BASE_LSB)) |
                   ((sideset_base >> 4) << PIO_SM0_PINCTRL_SIDESET_BASE_LSB);
}
static inline void sm_config_set_sideset_pins(pio_sm_config *c, uint sideset_base)
{
        sm_config_set_sideset_pin_base(c, sideset_base);
}
static inline void sm_config_set_sideset(pio_sm_config *c, uint bit_count, bool optional, bool pindirs)
{
        valid_params_if(HARDWARE_PIO, bit_count <= 5);
        valid_params_if(HARDWARE_PIO, !optional || bit_count >= 1);
        c->pinctrl = (c->pinctrl & ~PIO_SM0_PINCTRL_SIDESET_COUNT_BITS) | (bit_count << PIO_SM0_PINCTRL_SIDESET_COUNT_LSB);
        c->execctrl = (c->execctrl & ~(PIO_SM0_EXECCTRL_SIDE_EN_BITS | PIO_SM0_EXECCTRL_SIDE_PINDIR_BITS)) |
                      (_sim_pio_bool_to_bit(optional) << PIO_SM0_EXECCTRL_SIDE_EN_LSB) |
                      (_sim_pio_bool_to_bit(pindirs) << PIO_SM0_EXECCTRL_SIDE_PINDIR_LSB);
}
static inline void sm_config_set_clkdiv_int_frac8(pio_sm_config *c, uint32_t div_int, uint8_t div_frac8)
{
        invalid_params_if(HARDWARE_PIO, div_int >> 16);
        invalid_params_if(HARDWARE_PIO, div_int == 0 && div_frac8 != 0);
        c->clkdiv = (((uint)div_frac8) << PIO_SM0_CLKDIV_FRAC_LSB) | (((uint)div_int) << PIO_SM0_CLKDIV_INT_LSB);
}
static inline void sm_config_set_clkdiv_int_frac(pio_sm_config *c, uint16_t div_int, uint8_t div_frac8)
{
        sm_config_set_clkdiv_int_frac8(c, div_int, div_frac8);
}
static inline void pio_calculate_clkdiv8_from_float(float div, uint32_t *div_int, uint8_t *div_frac8)
{
        valid_params_if(HARDWARE_PIO, div >= 1 && div <= 65536);
#if PICO_PIO_CLKDIV_ROUND_NEAREST
        div += 0.5f / (1 << 8);
#endif
        *div_int = (uint16_t)div;
        if (*div_int == 0)
                *div_frac8 = 0;
        else
                *div_frac8 = (uint8_t)((div - (float)*div_int) * (1u << 8));
}
static inline void pio_calculate_clkdiv_from_float(float div, uint16_t *div_int16, uint8_t *div_frac8)
{
        uint32_t div_int;
        pio_calculate_clkdiv8_from_float(div, &div_int, div_frac8);
        *div_int16 = (uint16_t)div_int;
}
static inline void sm_config_set_clkdiv(pio_sm_config *c, float div)
{
        uint32_t div_int;
        uint8_t div_frac8;
        pio_calculate_clkdiv8_from_float(div, &div_int, &div_frac8);
        sm_config_set_clkdiv_int_frac8(c, div_int, div_frac8);
}
static inline void sm_config_set_wrap(pio_sm_config *c, uint wrap_target, uint wrap)
{
        valid_params_if(HARDWARE_PIO, wrap < PIO_INSTRUCTION_COUNT);
        valid_params_if(HARDWARE_PIO, wrap_target < PIO_INSTRUCTION_COUNT);
        c->execctrl = (c->execctrl & ~(PIO_SM0_EXECCTRL_WRAP_TOP_BITS | PIO_SM0_EXECCTRL_WRAP_BOTTOM_BITS)) |
                      (wrap_target << PIO_SM0_EXECCTRL_WRAP_BOTTOM_LSB) | (wrap << PIO_SM0_EXECCTRL_WRAP_TOP_LSB);
}
static inline void sm_config_set_jmp_pin(pio_sm_config *c, uint pin)
{
        check_pio_pin_param(pin);
        c->execctrl = (c->execctrl & ~PIO_SM0_EXECCTRL_JMP_PIN_BITS) | ((pin & 31) << PIO_SM0_EXECCTRL_JMP_PIN_LSB);
        c->pinhi = (c->pinhi & ~(31u << PINHI_EXECCTRL_LSB)) | ((pin >> 4) << PINHI_EXECCTRL_LSB);
}
static inline void sm_config_set_in_shift(pio_sm_config *c, bool shift_right, bool autopush, uint push_threshold)
{
        valid_params_if(HARDWARE_PIO, push_threshold <= 32);
        c->shiftctrl = (c->shiftctrl & ~(PIO_SM0_SHIFTCTRL_IN_SHIFTDIR_BITS | PIO_SM0_SHIFTCTRL_AUTOPUSH_BITS |
                                         PIO_SM0_SHIFTCTRL_PUSH_THRESH_BITS)) |
                       (_sim_pio_bool_to_bit(shift_right) << PIO_SM0_SHIFTCTRL_IN_SHIFTDIR_LSB) |
                       (_sim_pio_bool_to_bit(autopush) << PIO_SM0_SHIFTCTRL_AUTOPUSH_LSB) |
                       ((push_threshold & 0x1fu) << PIO_SM0_SHIFTCTRL_PUSH_THRESH_LSB);
}
static inline void sm_config_set_out_shift(pio_sm_config *c, bool shift_right, bool autopull, uint pull_threshold)
{
        valid_params_if(HARDWARE_PIO, pull_threshold <= 32);
        c->shiftctrl = (c->shiftctrl & ~(PIO_SM0_SHIFTCTRL_OUT_SHIFTDIR_BITS | PIO_SM0_SHIFTCTRL_AUTOPULL_BITS |
                                         PIO_SM0_SHIFTCTRL_PULL_THRESH_BITS)) |
                       (_sim_pio_bool_to_bit(shift_right) << PIO_SM0_SHIFTCTRL_OUT_SHIFTDIR_LSB) |
                       (_sim_pio_bool_to_bit(autopull) << PIO_SM0_SHIFTCTRL_AUTOPULL_LSB) |
                       ((pull_threshold & 0x1fu) << PIO_SM0_SHIFTCTRL_PULL_THRESH_LSB);
}
static inline void sm_config_set_fifo_join(pio_sm_config *c, enum pio_fifo_join join)
{
        valid_params_if(HARDWARE_PIO, join == PIO_FIFO_JOIN_NONE || join == PIO_FIFO_JOIN_TX || join == PIO_FIFO_JOIN_RX ||
                                      join == PIO_FIFO_JOIN_TXPUT || join == PIO_FIFO_JOIN_TXGET ||
                                      join == PIO_FIFO_JOIN_PUTGET);
        c->shiftctrl = (c->shiftctrl & (uint)~(PIO_SM0_SHIFTCTRL_FJOIN_TX_BITS | PIO_SM0_SHIFTCTRL_FJOIN_RX_BITS |
                                               PIO_SM0_SHIFTCTRL_FJOIN_RX_PUT_BITS | PIO_SM0_SHIFTCTRL_FJOIN_RX_GET_BITS)) |
                       (((uint)(join & 3)) << PIO_SM0_SHIFTCTRL_FJOIN_TX_LSB) |
                       (((uint)(join >> 2)) << PIO_SM0_SHIFTCTRL_FJOIN_RX_GET_LSB);
}
static inline void sm_config_set_out_special(pio_sm_config *c, bool sticky, bool has_enable_pin, uint enable_bit_index)
{
        c->execctrl = (c->execctrl & (uint)~(PIO_SM0_EXECCTRL_OUT_STICKY_BITS | PIO_SM0_EXECCTRL_INLINE_OUT_EN_BITS |
                                             PIO_SM0_EXECCTRL_OUT_EN_SEL_BITS)) |
                      (_sim_pio_bool_to_bit(sticky) << PIO_SM0_EXECCTRL_OUT_STICKY_LSB) |
                      (_sim_pio_bool_to_bit(has_enable_pin) << PIO_SM0_EXECCTRL_INLINE_OUT_EN_LSB) |
                      ((enable_bit_index << PIO_SM0_EXECCTRL_OUT_EN_SEL_LSB) & PIO_SM0_EXECCTRL_OUT_EN_SEL_BITS);
}
static inline void sm_config_set_mov_status(pio_sm_config *c, enum pio_mov_status_type status_sel, uint status_n)
{
        c->execctrl = (c->execctrl & ~(PIO_SM0_EXECCTRL_STATUS_SEL_BITS | PIO_SM0_EXECCTRL_STATUS_N_BITS)) |
                      ((((uint)status_sel) << PIO_SM0_EXECCTRL_STATUS_SEL_LSB) & PIO_SM0_EXECCTRL_STATUS_SEL_BITS) |
                      ((status_n << PIO_SM0_EXECCTRL_STATUS_N_LSB) & PIO_SM0_EXECCTRL_STATUS_N_BITS);
}
static inline pio_sm_config pio_get_default_sm_config(void)
{
        pio_sm_config c = {0, 0, 0, 0, 0};
        c.pinhi = (uint32_t)-1;
        sm_config_set_clkdiv_int_frac8(&c, 1, 0);
        sm_config_set_wrap(&c, 0, 31);
        sm_config_set_in_shift(&c, true, false, 32);
        sm_config_set_out_shift(&c, true, false, 32);
        return c;
}

/* ------------------------------------------------------------------------------------------ instances */
static inline uint pio_get_index(PIO pio)
{
        valid_params_if(HARDWARE_PIO, PIO_IS_INSTANCE(pio));
        return PIO_NUM(pio);
}
static inline uint pio_get_funcsel(PIO pio) { return (uint)PIO_FUNCSEL_NUM(pio, 0); }
static inline PIO pio_get_instance(uint instance)
{
        invalid_params_if(HARDWARE_PIO, instance >= NUM_PIOS);
        return PIO_INSTANCE(instance);
}
static inline void pio_gpio_init(PIO pio, uint pin)
{
        valid_params_if(HARDWARE_PIO, PIO_IS_INSTANCE(pio));
        valid_params_if(HARDWARE_PIO, pin < NUM_BANK0_GPIOS);
        gpio_set_function(pin, PIO_FUNCSEL_NUM(pio, pin));
}
static inline uint pio_get_dreq(PIO pio, uint sm, bool is_tx)
{
        valid_params_if(HARDWARE_PIO, sm < NUM_PIO_STATE_MACHINES);
        return PIO_DREQ_NUM(pio, sm, is_tx);
}
static inline int pio_get_irq_num(PIO pio, uint irqn) { return (int)PIO_IRQ_NUM(pio, irqn); }
static inline pio_interrupt_source_t pio_get_tx_fifo_not_full_interrupt_source(uint sm)
{
        return (pio_interrupt_source_t)(pis_sm0_tx_fifo_not_full + sm);
}
static inline pio_interrupt_source_t pio_get_rx_fifo_not_empty_interrupt_source(uint sm)
{
        return (pio_interrupt_source_t)(pis_sm0_rx_fifo_not_empty + sm);
}

typedef struct pio_program {
        const uint16_t *instructions;
        uint8_t length;
        int8_t origin;
        uint8_t pio_version;
        uint8_t used_gpio_ranges;
} pio_program_t;

/* ------------------------------------------------------------------------------------------ emulated (sim_pio.c) */
uint pio_get_gpio_base(PIO pio);
int  pio_set_gpio_base(PIO pio, uint gpio_base);
int  pio_sm_set_config(PIO pio, uint sm, const pio_sm_config *config);

bool pio_can_add_program(PIO pio, const pio_program_t *program);
bool pio_can_add_program_at_offset(PIO pio, const pio_program_t *program, uint offset);
int  pio_add_program(PIO pio, const pio_program_t *program);
int  pio_add_program_at_offset(PIO pio, const pio_program_t *program, uint offset);
void pio_remove_program(PIO pio, const pio_program_t *program, uint loaded_offset);
void pio_clear_instruction_memory(PIO pio);

int  pio_sm_init(PIO pio, uint sm, uint initial_pc, const pio_sm_config *config);
void pio_sm_set_enabled(PIO pio, uint sm, bool enabled);
void pio_set_sm_mask_enabled(PIO pio, uint32_t mask, bool enabled);
void pio_set_sm_multi_mask_enabled(PIO pio, uint32_t mask_prev, uint32_t mask, uint32_t mask_next, bool enabled);
void pio_sm_restart(PIO pio, uint sm);
void pio_restart_sm_mask(PIO pio, uint32_t mask);
void pio_sm_clkdiv_restart(PIO pio, uint sm);
void pio_clkdiv_restart_sm_mask(PIO pio, uint32_t mask);
void pio_clkdiv_restart_sm_multi_mask(PIO pio, uint32_t mask_prev, uint32_t mask, uint32_t mask_next);
void pio_enable_sm_mask_in_sync(PIO pio, uint32_t mask);
void pio_enable_sm_multi_mask_in_sync(PIO pio, uint32_t mask_prev, uint32_t mask, uint32_t mask_next);

void pio_set_irq0_source_enabled(PIO pio, pio_interrupt_source_t source, bool enabled);
void pio_set_irq1_source_enabled(PIO pio, pio_interrupt_source_t source, bool enabled);
void pio_set_irq0_source_mask_enabled(PIO pio, uint32_t source_mask, bool enabled);
void pio_set_irq1_source_mask_enabled(PIO pio, uint32_t source_mask, bool enabled);
void pio_set_irqn_source_enabled(PIO pio, uint irq_index, pio_interrupt_source_t source, bool enabled);
void pio_set_irqn_source_mask_enabled(PIO pio, uint irq_index, uint32_t source_mask, bool enabled);
bool pio_interrupt_get(PIO pio, uint pio_interrupt_num);
void pio_interrupt_clear(PIO pio, uint pio_interrupt_num);

uint8_t pio_sm_get_pc(PIO pio, uint sm);
void pio_sm_exec(PIO pio, uint sm, uint instr);
bool pio_sm_is_exec_stalled(PIO pio, uint sm);
void pio_sm_exec_wait_blocking(PIO pio, uint sm, uint instr);
void pio_sm_set_wrap(PIO pio, uint sm, uint wrap_target, uint wrap);
void pio_sm_set_out_pins(PIO pio, uint sm, uint out_base, uint out_count);
void pio_sm_set_set_pins(PIO pio, uint sm, uint set_base, uint set_count);
void pio_sm_set_in_pins(PIO pio, uint sm, uint in_base);
void pio_sm_set_sideset_pins(PIO pio, uint sm, uint sideset_base);
void pio_sm_set_jmp_pin(PIO pio, uint sm, uint pin);

void     pio_sm_put(PIO pio, uint sm, uint32_t data);
uint32_t pio_sm_get(PIO pio, uint sm);
bool pio_sm_is_rx_fifo_full(PIO pio, uint sm);
bool pio_sm_is_rx_fifo_empty(PIO pio, uint sm);
uint pio_sm_get_rx_fifo_level(PIO pio, uint sm);
bool pio_sm_is_tx_fifo_full(PIO pio, uint sm);
bool pio_sm_is_tx_fifo_empty(PIO pio, uint sm);
uint pio_sm_get_tx_fifo_level(PIO pio, uint sm);
void     pio_sm_put_blocking(PIO pio, uint sm, uint32_t data);
uint32_t pio_sm_get_blocking(PIO pio, uint sm);
void pio_sm_drain_tx_fifo(PIO pio, uint sm);
void pio_sm_set_clkdiv_int_frac8(PIO pio, uint sm, uint32_t div_int, uint8_t div_frac8);
static inline void pio_sm_set_clkdiv_int_frac(PIO pio, uint sm, uint16_t div_int, uint8_t div_frac8)
{
        pio_sm_set_clkdiv_int_frac8(pio, sm, div_int, div_frac8);
}
static inline void pio_sm_set_clkdiv(PIO pio, uint sm, float div)
{
        uint32_t div_int;
        uint8_t div_frac8;
        pio_calculate_clkdiv8_from_float(div, &div_int, &div_frac8);
        pio_sm_set_clkdiv_int_frac8(pio, sm, div_int, div_frac8);
}
void pio_sm_clear_fifos(PIO pio, uint sm);

void pio_sm_set_pins(PIO pio, uint sm, uint32_t pin_values);
void pio_sm_set_pins64(PIO pio, uint sm, uint64_t pin_values);
void pio_sm_set_pins_with_mask(PIO pio, uint sm, uint32_t pin_values, uint32_t pin_mask);
void pio_sm_set_pins_with_mask64(PIO pio, uint sm, uint64_t pin_values, uint64_t pin_mask);
void pio_sm_set_pindirs_with_mask(PIO pio, uint sm, uint32_t pin_dirs, uint32_t pin_mask);
void pio_sm_set_pindirs_with_mask64(PIO pio, uint sm, uint64_t pin_dirs, uint64_t pin_mask);
int  pio_sm_set_consecutive_pindirs(PIO pio, uint sm, uint pins_base, uint pin_count, bool is_out);
void pio_set_input_sync_bypass_with_mask(PIO pio, uint32_t bypass_enables, uint32_t pin_mask);
void pio_set_input_sync_bypass_with_mask64(PIO pio, uint64_t bypass_enables, uint64_t pin_mask);

void pio_sm_claim(PIO pio, uint sm);
void pio_claim_sm_mask(PIO pio, uint sm_mask);
void pio_sm_unclaim(PIO pio, uint sm);
int  pio_claim_unused_sm(PIO pio, bool required);
bool pio_sm_is_claimed(PIO pio, uint sm);
bool pio_claim_free_sm_and_add_program(const pio_program_t *program, PIO *pio_out, uint *sm_out, uint *offset_out);
bool pio_claim_free_sm_and_add_program_for_gpio_range(const pio_program_t *program, PIO *pio_out, uint *sm_out,
                                                      uint *offset_out, uint gpio_start, uint gpio_count,
                                                      bool set_gpio_base);
void pio_remove_program_and_unclaim_sm(const pio_program_t *program, PIO pio, uint sm, uint offset);

#ifdef __cplusplus
}
#endif
#endif
