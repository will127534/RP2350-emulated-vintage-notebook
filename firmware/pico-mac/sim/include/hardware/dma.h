/*
 * Stand-in for hardware/dma.h (Pico SDK 2.3.0 API, RP2350: 16 channels, 4 IRQ lines) on the virtual board. The DMA
 * engine is modelled in sim/hal/sim_dma.c.
 *
 * - dma_channel_config and the channel_config_* helpers are the SDK's (same CTRL register encoding).
 * - Everything that touches the hardware is a real function acting on the model directly (so a trigger that
 *   writes the value already in a register still triggers).
 * - Addresses are host pointers. A write address equal to &pioN->txf[sm] targets that state machine's TX FIFO;
 *   a read address equal to &pioN->rxf[sm] pops its RX FIFO; anything else is plain host memory.
 */
#ifndef _HARDWARE_DMA_H
#define _HARDWARE_DMA_H

#include "pico.h"
#include "hardware/structs/dma.h"
#include "hardware/regs/dreq.h"
#include "hardware/regs/intctrl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DMA_IRQ_NUM(irq_index) (DMA_IRQ_0 + (irq_index))

typedef enum dma_channel_transfer_size {
        DMA_SIZE_8 = 0,
        DMA_SIZE_16 = 1,
        DMA_SIZE_32 = 2
} dma_channel_transfer_size_t;

typedef enum dma_address_update_type {
        DMA_ADDRESS_UPDATE_NONE = 0,
        DMA_ADDRESS_UPDATE_INCREMENT = 1,
        DMA_ADDRESS_UPDATE_INCREMENT_BY_TWO = 2,
        DMA_ADDRESS_UPDATE_DECREMENT = 3,
} dma_address_update_type_t;

typedef struct {
        uint32_t ctrl;
} dma_channel_config_t;
typedef dma_channel_config_t dma_channel_config;

#define DMA_ADDRESS_UPDATE_TYPE_TO_DMA_CH_CTRL_READ_BITS(u) \
        ((((u) & 1) << DMA_CH0_CTRL_TRIG_INCR_READ_LSB) | (((u) & 2) << (DMA_CH0_CTRL_TRIG_INCR_READ_REV_LSB - 1)))
#define DMA_ADDRESS_UPDATE_TYPE_TO_DMA_CH_CTRL_WRITE_BITS(u) \
        ((((u) & 1) << DMA_CH0_CTRL_TRIG_INCR_WRITE_LSB) | (((u) & 2) << (DMA_CH0_CTRL_TRIG_INCR_WRITE_REV_LSB - 1)))
#define DMA_CH_CTRL_ALL_ADDRESS_UPDATE_READ_BITS (DMA_CH0_CTRL_TRIG_INCR_READ_BITS | DMA_CH0_CTRL_TRIG_INCR_READ_REV_BITS)
#define DMA_CH_CTRL_ALL_ADDRESS_UPDATE_WRITE_BITS (DMA_CH0_CTRL_TRIG_INCR_WRITE_BITS | DMA_CH0_CTRL_TRIG_INCR_WRITE_REV_BITS)

static inline uint32_t _sim_dma_b2b(bool b) { return b ? 1u : 0u; }

static inline void channel_config_set_read_address_update_type(dma_channel_config_t *c, dma_address_update_type_t t)
{
        c->ctrl = (c->ctrl & ~DMA_CH_CTRL_ALL_ADDRESS_UPDATE_READ_BITS) | DMA_ADDRESS_UPDATE_TYPE_TO_DMA_CH_CTRL_READ_BITS(t);
}
static inline void channel_config_set_write_address_update_type(dma_channel_config_t *c, dma_address_update_type_t t)
{
        c->ctrl = (c->ctrl & ~DMA_CH_CTRL_ALL_ADDRESS_UPDATE_WRITE_BITS) | DMA_ADDRESS_UPDATE_TYPE_TO_DMA_CH_CTRL_WRITE_BITS(t);
}
static inline void channel_config_set_read_increment(dma_channel_config_t *c, bool incr)
{
        channel_config_set_read_address_update_type(c, incr ? DMA_ADDRESS_UPDATE_INCREMENT : DMA_ADDRESS_UPDATE_NONE);
}
static inline void channel_config_set_write_increment(dma_channel_config_t *c, bool incr)
{
        channel_config_set_write_address_update_type(c, incr ? DMA_ADDRESS_UPDATE_INCREMENT : DMA_ADDRESS_UPDATE_NONE);
}
static inline void channel_config_set_dreq(dma_channel_config_t *c, uint dreq)
{
        c->ctrl = (c->ctrl & ~DMA_CH0_CTRL_TRIG_TREQ_SEL_BITS) | (dreq << DMA_CH0_CTRL_TRIG_TREQ_SEL_LSB);
}
static inline void channel_config_set_chain_to(dma_channel_config_t *c, uint chain_to)
{
        c->ctrl = (c->ctrl & ~DMA_CH0_CTRL_TRIG_CHAIN_TO_BITS) | (chain_to << DMA_CH0_CTRL_TRIG_CHAIN_TO_LSB);
}
static inline void channel_config_set_transfer_data_size(dma_channel_config_t *c, dma_channel_transfer_size_t size)
{
        c->ctrl = (c->ctrl & ~DMA_CH0_CTRL_TRIG_DATA_SIZE_BITS) | (((uint)size) << DMA_CH0_CTRL_TRIG_DATA_SIZE_LSB);
}
static inline void channel_config_set_ring(dma_channel_config_t *c, bool write, uint size_bits)
{
        c->ctrl = (c->ctrl & ~(DMA_CH0_CTRL_TRIG_RING_SIZE_BITS | DMA_CH0_CTRL_TRIG_RING_SEL_BITS)) |
                  (size_bits << DMA_CH0_CTRL_TRIG_RING_SIZE_LSB) | (_sim_dma_b2b(write) << DMA_CH0_CTRL_TRIG_RING_SEL_LSB);
}
static inline void channel_config_set_bswap(dma_channel_config_t *c, bool bswap)
{
        c->ctrl = (c->ctrl & ~DMA_CH0_CTRL_TRIG_BSWAP_BITS) | (_sim_dma_b2b(bswap) << DMA_CH0_CTRL_TRIG_BSWAP_LSB);
}
static inline void channel_config_set_irq_quiet(dma_channel_config_t *c, bool irq_quiet)
{
        c->ctrl = (c->ctrl & ~DMA_CH0_CTRL_TRIG_IRQ_QUIET_BITS) | (_sim_dma_b2b(irq_quiet) << DMA_CH0_CTRL_TRIG_IRQ_QUIET_LSB);
}
static inline void channel_config_set_high_priority(dma_channel_config_t *c, bool high_priority)
{
        c->ctrl = (c->ctrl & ~DMA_CH0_CTRL_TRIG_HIGH_PRIORITY_BITS) |
                  (_sim_dma_b2b(high_priority) << DMA_CH0_CTRL_TRIG_HIGH_PRIORITY_LSB);
}
static inline void channel_config_set_enable(dma_channel_config_t *c, bool enable)
{
        c->ctrl = (c->ctrl & ~DMA_CH0_CTRL_TRIG_EN_BITS) | (_sim_dma_b2b(enable) << DMA_CH0_CTRL_TRIG_EN_LSB);
}
static inline void channel_config_set_sniff_enable(dma_channel_config_t *c, bool sniff_enable)
{
        c->ctrl = (c->ctrl & ~DMA_CH0_CTRL_TRIG_SNIFF_EN_BITS) | (_sim_dma_b2b(sniff_enable) << DMA_CH0_CTRL_TRIG_SNIFF_EN_LSB);
}
static inline dma_channel_config_t dma_channel_get_default_config(uint channel)
{
        dma_channel_config_t c = {0};
        channel_config_set_read_increment(&c, true);
        channel_config_set_write_increment(&c, false);
        channel_config_set_dreq(&c, DREQ_FORCE);
        channel_config_set_chain_to(&c, channel);
        channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
        channel_config_set_ring(&c, false, 0);
        channel_config_set_bswap(&c, false);
        channel_config_set_irq_quiet(&c, false);
        channel_config_set_enable(&c, true);
        channel_config_set_sniff_enable(&c, false);
        channel_config_set_high_priority(&c, false);
        return c;
}
static inline uint32_t channel_config_get_ctrl_value(const dma_channel_config_t *config) { return config->ctrl; }

static inline uint32_t dma_encode_transfer_count(uint transfer_count)
{
        invalid_params_if(HARDWARE_DMA, transfer_count & DMA_CH0_TRANS_COUNT_MODE_BITS);
        return transfer_count & DMA_CH0_TRANS_COUNT_COUNT_BITS;
}
static inline uint32_t dma_encode_transfer_count_with_self_trigger(uint transfer_count)
{
        return dma_encode_transfer_count(transfer_count) |
               (DMA_CH0_TRANS_COUNT_MODE_VALUE_TRIGGER_SELF << DMA_CH0_TRANS_COUNT_MODE_LSB);
}
static inline uint32_t dma_encode_endless_transfer_count(void) { return 0xffffffffu; }

static inline dma_channel_hw_t *dma_channel_hw_addr(uint channel) { return &dma_hw->ch[channel]; }
static inline int dma_get_irq_num(uint irq_index) { return (int)DMA_IRQ_NUM(irq_index); }
static inline uint dma_get_timer_dreq(uint timer_num) { return DREQ_DMA_TIMER0 + timer_num; }

/* ------------------------------------------------------------------------------------------ modelled (sim_dma.c) */
void dma_channel_claim(uint channel);
void dma_claim_mask(uint32_t channel_mask);
void dma_channel_unclaim(uint channel);
void dma_unclaim_mask(uint32_t channel_mask);
int  dma_claim_unused_channel(bool required);
bool dma_channel_is_claimed(uint channel);

dma_channel_config_t dma_get_channel_config(uint channel);
void dma_channel_set_config(uint channel, const dma_channel_config_t *config, bool trigger);
void dma_channel_set_read_addr(uint channel, const volatile void *read_addr, bool trigger);
void dma_channel_set_write_addr(uint channel, volatile void *write_addr, bool trigger);
void dma_channel_set_transfer_count(uint channel, uint32_t encoded_transfer_count, bool trigger);
static inline void dma_channel_set_trans_count(uint channel, uint32_t trans_count, bool trigger)
{
        dma_channel_set_transfer_count(channel, trans_count, trigger);
}
void dma_channel_configure(uint channel, const dma_channel_config_t *config, volatile void *write_addr,
                           const volatile void *read_addr, uint32_t encoded_transfer_count, bool trigger);
void dma_channel_transfer_from_buffer_now(uint channel, const volatile void *read_addr, uint32_t encoded_transfer_count);
void dma_channel_transfer_to_buffer_now(uint channel, volatile void *write_addr, uint32_t encoded_transfer_count);
void dma_start_channel_mask(uint32_t chan_mask);
static inline void dma_channel_start(uint channel) { dma_start_channel_mask(1u << channel); }
void dma_channel_abort(uint channel);

void dma_channel_set_irq0_enabled(uint channel, bool enabled);
void dma_set_irq0_channel_mask_enabled(uint32_t channel_mask, bool enabled);
void dma_channel_set_irq1_enabled(uint channel, bool enabled);
void dma_set_irq1_channel_mask_enabled(uint32_t channel_mask, bool enabled);
void dma_irqn_set_channel_enabled(uint irq_index, uint channel, bool enabled);
void dma_irqn_set_channel_mask_enabled(uint irq_index, uint32_t channel_mask, bool enabled);
bool dma_irqn_get_channel_status(uint irq_index, uint channel);
static inline bool dma_channel_get_irq0_status(uint channel) { return dma_irqn_get_channel_status(0, channel); }
static inline bool dma_channel_get_irq1_status(uint channel) { return dma_irqn_get_channel_status(1, channel); }
void dma_irqn_acknowledge_channel(uint irq_index, uint channel);
static inline void dma_channel_acknowledge_irq0(uint channel) { dma_irqn_acknowledge_channel(0, channel); }
static inline void dma_channel_acknowledge_irq1(uint channel) { dma_irqn_acknowledge_channel(1, channel); }

bool dma_channel_is_busy(uint channel);
static inline void dma_channel_wait_for_finish_blocking(uint channel)
{
        while (dma_channel_is_busy(channel))
                tight_loop_contents();
        __compiler_memory_barrier();
}

/* Sniffer: configuration is stored, the CRC/checksum is not computed (the firmware does not use it). */
void dma_sniffer_enable(uint channel, uint mode, bool force_channel_enable);
void dma_sniffer_set_byte_swap_enabled(bool swap);
void dma_sniffer_set_output_invert_enabled(bool invert);
void dma_sniffer_set_output_reverse_enabled(bool reverse);
void dma_sniffer_disable(void);
void dma_sniffer_set_data_accumulator(uint32_t seed_value);
uint32_t dma_sniffer_get_data_accumulator(void);

/* DMA pacing timers: claims and fraction are stored; pacing by DREQ_DMA_TIMERn is not modelled. */
void dma_timer_claim(uint timer);
void dma_timer_unclaim(uint timer);
int  dma_claim_unused_timer(bool required);
bool dma_timer_is_claimed(uint timer);
void dma_timer_set_fraction(uint timer, uint16_t numerator, uint16_t denominator);

void dma_channel_cleanup(uint channel);

#ifdef __cplusplus
}
#endif
#endif
