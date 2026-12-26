/*
 * Virtual board: DMA model (RP2350: 16 channels, 4 IRQ lines) plus the hardware/dma.h functions.
 *
 * Model
 *   Each channel has live READ_ADDR / WRITE_ADDR (host pointers), a RELOAD value (what was written to
 *   TRANS_COUNT) and a live transfer counter, CTRL and BUSY. A trigger (EN set, not busy) copies RELOAD into the
 *   live counter and makes the channel busy. A busy channel moves one element at a time while its DREQ allows:
 *     DREQ_FORCE            always (runs to completion inside the call that triggered it)
 *     DREQ_PIOx_TXy         while that TX FIFO has space (pushed via sim_pio_txf_push)
 *     DREQ_PIOx_RXy         while that RX FIFO has data
 *     anything else         not modelled: the channel stalls and the first use is logged + recorded as a failure
 *   Data moves are host memory reads/writes, except that a write address equal to &pioN->txf[sm] pushes that TX
 *   FIFO (8/16-bit writes replicated across the word like the bus does) and a read address equal to
 *   &pioN->rxf[sm] pops that RX FIFO. The PIO emulator kicks the DMA model whenever it pops/pushes a FIFO whose
 *   DREQ a busy channel uses, so FIFOs are refilled within the same PIO cycle.
 *   On completion: BUSY clears; unless IRQ_QUIET, the channel's INTR bit is set and every DMA_IRQ_n line with the
 *   channel enabled (INTEn) is raised with sim_irq_raise(); TRANS_COUNT mode TRIGGER_SELF retriggers the
 *   channel; CHAIN_TO (if not itself) is triggered. Writing 0 to a trigger alias is a null trigger (no start; with
 *   IRQ_QUIET it raises the IRQ instead), as on the real block.
 *
 * Locking: every public function takes sim_lock(). sim_dma_sync_regs() does a lock-free check first.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "sim.h"
#include "sim_piodma.h"
#include "hardware/dma.h"

#define NCH NUM_DMA_CHANNELS
#define NIRQ NUM_DMA_IRQS

#define CTRL_WRITABLE (~(DMA_CH0_CTRL_TRIG_BUSY_BITS | DMA_CH0_CTRL_TRIG_AHB_ERROR_BITS | \
                         DMA_CH0_CTRL_TRIG_READ_ERROR_BITS | DMA_CH0_CTRL_TRIG_WRITE_ERROR_BITS))

typedef struct {
        uintptr_t read_addr, write_addr;
        uint32_t  reload;               /* TRANS_COUNT as written (mode + count) */
        uint32_t  count;                /* live counter */
        uint32_t  ctrl;                 /* without BUSY */
        bool      busy;
        uint32_t  completions;
        bool      warned_dreq, warned_overflow, warned_target;
        /* cached classification of the current write / read address */
        uintptr_t w_cache, r_cache;
        int8_t    w_pio, w_sm, r_pio, r_sm;
} ch_t;

dma_hw_t sim_dma_regs;
volatile uint32_t sim_dma_pio_dreq_mask;

static dma_hw_t g_pub;                  /* what the last refresh wrote into sim_dma_regs */
static ch_t     g_ch[NCH];
static uint32_t g_intr;
static uint32_t g_inte[NIRQ], g_intf[NIRQ];
static uint32_t g_claimed, g_touched;
static uint32_t g_timer_claimed;
static uint32_t g_timer_frac[NUM_DMA_TIMERS];
static uint32_t g_sniff_ctrl, g_sniff_data;
static uint32_t g_work;
static int      g_processing;
static volatile uint32_t g_gen = 1, g_pub_gen;
static uint32_t g_snap[NIRQ];
static uint32_t g_snap_comp[NIRQ][NCH];
static bool     g_init;

static void ensure_init(void)
{
        if (g_init)
                return;
        g_init = true;
        for (unsigned c = 0; c < NCH; c++) {
                g_ch[c].w_cache = g_ch[c].r_cache = (uintptr_t)-1;
                /* reset CTRL: CHAIN_TO = self */
                g_ch[c].ctrl = c << DMA_CH0_CTRL_TRIG_CHAIN_TO_LSB;
        }
}

static inline void bump(void) { __atomic_add_fetch(&g_gen, 1, __ATOMIC_RELEASE); }

static void update_dreq_mask(void)
{
        uint32_t m = 0;
        for (unsigned c = 0; c < NCH; c++) {
                if (!g_ch[c].busy)
                        continue;
                unsigned treq = (g_ch[c].ctrl & DMA_CH0_CTRL_TRIG_TREQ_SEL_BITS) >> DMA_CH0_CTRL_TRIG_TREQ_SEL_LSB;
                if (treq < 24)
                        m |= 1u << treq;
        }
        sim_dma_pio_dreq_mask = m;
}

static void raise_lines(uint32_t bit)
{
        for (unsigned n = 0; n < NIRQ; n++)
                if ((g_inte[n] | g_intf[n]) & bit)
                        sim_irq_raise(DMA_IRQ_0 + n);
}

static void trigger(unsigned c)
{
        ch_t *ch = &g_ch[c];
        g_touched |= 1u << c;
        if (!(ch->ctrl & DMA_CH0_CTRL_TRIG_EN_BITS) || ch->busy)
                return;
        ch->count = ch->reload & DMA_CH0_TRANS_COUNT_COUNT_BITS;
        ch->busy = true;
        g_work |= 1u << c;
        update_dreq_mask();
        bump();
}

static void null_trigger(unsigned c)
{
        ch_t *ch = &g_ch[c];
        if (ch->ctrl & DMA_CH0_CTRL_TRIG_IRQ_QUIET_BITS) {
                g_intr |= 1u << c;
                ch->completions++;
                raise_lines(1u << c);
                bump();
        }
}

static void complete(unsigned c)
{
        ch_t *ch = &g_ch[c];
        ch->busy = false;
        ch->completions++;
        if (!(ch->ctrl & DMA_CH0_CTRL_TRIG_IRQ_QUIET_BITS)) {
                g_intr |= 1u << c;
                raise_lines(1u << c);
        }
        update_dreq_mask();
        bump();
        if ((ch->reload >> DMA_CH0_TRANS_COUNT_MODE_LSB) == DMA_CH0_TRANS_COUNT_MODE_VALUE_TRIGGER_SELF)
                trigger(c);
        unsigned chain = (ch->ctrl & DMA_CH0_CTRL_TRIG_CHAIN_TO_BITS) >> DMA_CH0_CTRL_TRIG_CHAIN_TO_LSB;
        if (chain != c)
                trigger(chain);
}

static inline uintptr_t addr_step(uintptr_t a, uint32_t ctrl, bool is_write, unsigned sz)
{
        bool inc = ctrl & (is_write ? DMA_CH0_CTRL_TRIG_INCR_WRITE_BITS : DMA_CH0_CTRL_TRIG_INCR_READ_BITS);
        bool rev = ctrl & (is_write ? DMA_CH0_CTRL_TRIG_INCR_WRITE_REV_BITS : DMA_CH0_CTRL_TRIG_INCR_READ_REV_BITS);
        intptr_t d;
        if (inc && !rev)
                d = (intptr_t)sz;
        else if (!inc && rev)
                d = 2 * (intptr_t)sz;
        else if (inc && rev)
                d = -(intptr_t)sz;
        else
                return a;
        unsigned ring = (ctrl & DMA_CH0_CTRL_TRIG_RING_SIZE_BITS) >> DMA_CH0_CTRL_TRIG_RING_SIZE_LSB;
        bool ring_w = (ctrl & DMA_CH0_CTRL_TRIG_RING_SEL_BITS) != 0;
        uintptr_t n = a + (uintptr_t)d;
        if (ring && ring_w == is_write) {
                uintptr_t m = ((uintptr_t)1 << ring) - 1u;
                n = (a & ~m) | (n & m);
        }
        return n;
}

static bool in_dma_regs(uintptr_t a)
{
        return a >= (uintptr_t)&sim_dma_regs && a < (uintptr_t)&sim_dma_regs + sizeof(sim_dma_regs);
}

/* Run channel c while its DREQ allows. Returns the number of elements moved. */
static uint32_t run_channel(unsigned c, uint32_t budget)
{
        ch_t *ch = &g_ch[c];
        uint32_t moved = 0;
        while (ch->busy && budget) {
                const uint32_t ctrl = ch->ctrl;
                const bool endless = (ch->reload >> DMA_CH0_TRANS_COUNT_MODE_LSB) == DMA_CH0_TRANS_COUNT_MODE_VALUE_ENDLESS;
                if (!endless && ch->count == 0) {
                        complete(c);
                        break;
                }
                if (!(ctrl & DMA_CH0_CTRL_TRIG_EN_BITS))
                        break;          /* paused */
                unsigned treq = (ctrl & DMA_CH0_CTRL_TRIG_TREQ_SEL_BITS) >> DMA_CH0_CTRL_TRIG_TREQ_SEL_LSB;
                if (treq < 24) {
                        unsigned pi = treq / 8u, smi = treq % 4u;
                        if ((treq % 8u) < 4u) {
                                if (sim_pio_txf_level(pi, smi) >= sim_pio_txf_depth(pi, smi))
                                        break;
                        } else {
                                if (!sim_pio_rxf_level(pi, smi))
                                        break;
                        }
                } else if (treq != DREQ_FORCE) {
                        if (!ch->warned_dreq) {
                                ch->warned_dreq = true;
                                sim_log("dma", "channel %u: DREQ %u is not modelled; the channel stalls", c, treq);
                                sim_fail("dma", "channel %u uses unmodelled DREQ %u", c, treq);
                        }
                        break;
                }

                const unsigned ds = (ctrl & DMA_CH0_CTRL_TRIG_DATA_SIZE_BITS) >> DMA_CH0_CTRL_TRIG_DATA_SIZE_LSB;
                const unsigned sz = 1u << (ds > 2 ? 2 : ds);

                /* read */
                if (ch->r_cache != ch->read_addr) {
                        unsigned pi, smi;
                        ch->r_cache = ch->read_addr;
                        if (sim_pio_rxf_addr((const volatile void *)ch->read_addr, &pi, &smi)) {
                                ch->r_pio = (int8_t)pi;
                                ch->r_sm = (int8_t)smi;
                        } else {
                                ch->r_pio = -1;
                        }
                }
                uint32_t v = 0;
                if (ch->r_pio >= 0) {
                        if (!sim_pio_rxf_pop((unsigned)ch->r_pio, (unsigned)ch->r_sm, &v))
                                v = 0;
                } else if (ch->read_addr) {
                        const void *src = (const void *)ch->read_addr;
                        if (sz == 4) { uint32_t t; memcpy(&t, src, 4); v = t; }
                        else if (sz == 2) { uint16_t t; memcpy(&t, src, 2); v = t; }
                        else { v = *(const uint8_t *)src; }
                } else {
                        sim_fail("dma", "channel %u reads from NULL", c);
                        ch->busy = false;
                        update_dreq_mask();
                        bump();
                        break;
                }
                if (ctrl & DMA_CH0_CTRL_TRIG_BSWAP_BITS) {
                        if (sz == 4)
                                v = __builtin_bswap32(v);
                        else if (sz == 2)
                                v = (uint32_t)__builtin_bswap16((uint16_t)v);
                }

                /* write */
                if (ch->w_cache != ch->write_addr) {
                        unsigned pi, smi;
                        ch->w_cache = ch->write_addr;
                        if (sim_pio_txf_addr((const volatile void *)ch->write_addr, &pi, &smi)) {
                                ch->w_pio = (int8_t)pi;
                                ch->w_sm = (int8_t)smi;
                        } else {
                                ch->w_pio = -1;
                        }
                }
                if (ch->w_pio >= 0) {
                        uint32_t w = sz == 4 ? v : (sz == 2 ? (v & 0xffffu) * 0x00010001u : (v & 0xffu) * 0x01010101u);
                        if (!sim_pio_txf_push((unsigned)ch->w_pio, (unsigned)ch->w_sm, w) && !ch->warned_overflow) {
                                ch->warned_overflow = true;
                                sim_log("dma", "channel %u: PIO%d SM%d TX FIFO full, write dropped (unpaced DMA?)",
                                        c, ch->w_pio, ch->w_sm);
                        }
                } else if (in_dma_regs(ch->write_addr) || !ch->write_addr) {
                        if (!ch->warned_target) {
                                ch->warned_target = true;
                                sim_fail("dma", "channel %u writes to %s (not modelled)", c,
                                         ch->write_addr ? "DMA registers" : "NULL");
                        }
                } else {
                        void *dst = (void *)ch->write_addr;
                        if (sz == 4) { uint32_t t = v; memcpy(dst, &t, 4); }
                        else if (sz == 2) { uint16_t t = (uint16_t)v; memcpy(dst, &t, 2); }
                        else { *(uint8_t *)dst = (uint8_t)v; }
                }

                ch->read_addr = addr_step(ch->read_addr, ctrl, false, sz);
                ch->write_addr = addr_step(ch->write_addr, ctrl, true, sz);
                if (!endless)
                        ch->count--;
                moved++;
                budget--;
        }
        return moved;
}

static void process(void)
{
        if (g_processing)
                return;
        g_processing = 1;
        uint32_t budget = 1u << 24;     /* elements per call; leftovers continue at the next service */
        bool moved_any = false;
        while (g_work && budget) {
                unsigned c = (unsigned)__builtin_ctz(g_work);
                g_work &= ~(1u << c);
                uint32_t m = run_channel(c, budget);
                budget -= m > budget ? budget : m;
                if (m)
                        moved_any = true;
                if (g_ch[c].busy && !budget)
                        g_work |= 1u << c;
        }
        if (moved_any)
                bump();
        g_processing = 0;
}

void sim_dma_dreq_kick(unsigned dreq)
{
        sim_lock();
        ensure_init();
        for (unsigned c = 0; c < NCH; c++) {
                if (!g_ch[c].busy)
                        continue;
                unsigned treq = (g_ch[c].ctrl & DMA_CH0_CTRL_TRIG_TREQ_SEL_BITS) >> DMA_CH0_CTRL_TRIG_TREQ_SEL_LSB;
                if (treq == dreq)
                        g_work |= 1u << c;
        }
        process();
        sim_unlock();
}

void sim_dma_service(uint64_t now_ns)
{
        (void)now_ns;
        sim_lock();
        ensure_init();
        for (unsigned c = 0; c < NCH; c++)
                if (g_ch[c].busy)
                        g_work |= 1u << c;
        process();
        sim_unlock();
}

/* ======================================================================================== register views */
static void refresh(void)
{
        dma_hw_t *r = &sim_dma_regs;
        for (unsigned c = 0; c < NCH; c++) {
                ch_t *ch = &g_ch[c];
                dma_channel_hw_t *h = &r->ch[c];
                uint32_t ctrl = ch->ctrl | (ch->busy ? DMA_CH0_CTRL_TRIG_BUSY_BITS : 0);
                h->read_addr = h->al1_read_addr = h->al2_read_addr = h->al3_read_addr_trig = ch->read_addr;
                h->write_addr = h->al1_write_addr = h->al2_write_addr_trig = h->al3_write_addr = ch->write_addr;
                h->transfer_count = h->al1_transfer_count_trig = h->al2_transfer_count = h->al3_transfer_count = ch->count;
                h->ctrl_trig = h->al1_ctrl = h->al2_ctrl = h->al3_ctrl = ctrl;
        }
        r->intr = g_intr;
        for (unsigned n = 0; n < NIRQ; n++) {
                r->irq_ctrl[n].inte = g_inte[n];
                r->irq_ctrl[n].intf = g_intf[n];
                r->irq_ctrl[n].ints = (g_intr & g_inte[n]) | g_intf[n];
        }
        for (unsigned t = 0; t < NUM_DMA_TIMERS; t++)
                r->timer[t] = g_timer_frac[t];
        r->multi_channel_trigger = 0;
        r->sniff_ctrl = g_sniff_ctrl;
        r->sniff_data = g_sniff_data;
        *(volatile uint32_t *)&r->fifo_levels = 0;
        r->abort = 0;
        *(volatile uint32_t *)&r->n_channels = NCH;
        memcpy(&g_pub, (const void *)r, sizeof(g_pub));
        g_pub_gen = __atomic_load_n(&g_gen, __ATOMIC_ACQUIRE);
}

static bool regs_changed(void)
{
        const dma_hw_t *r = &sim_dma_regs;
        if (r->intr != g_pub.intr || r->multi_channel_trigger || r->abort ||
            r->sniff_ctrl != g_pub.sniff_ctrl || r->sniff_data != g_pub.sniff_data)
                return true;
        if (memcmp((const void *)&r->irq_ctrl[0], &g_pub.irq_ctrl[0], sizeof(g_pub.irq_ctrl)))
                return true;
        if (memcmp((const void *)&r->timer[0], (const void *)&g_pub.timer[0], sizeof(g_pub.timer)))
                return true;
        uint32_t m = g_claimed | g_touched;
        while (m) {
                unsigned c = (unsigned)__builtin_ctz(m);
                m &= m - 1u;
                if (memcmp((const void *)&r->ch[c], &g_pub.ch[c], sizeof(dma_channel_hw_t)))
                        return true;
        }
        return false;
}

/* Apply what the firmware wrote into sim_dma_regs since the last refresh. Lock held. */
static void apply_writes(void)
{
        dma_hw_t *r = &sim_dma_regs;
        bool any_trigger = false;

        /* triggers below must see the PIO at "now" */
        if (r->multi_channel_trigger)
                any_trigger = true;
        for (unsigned c = 0; c < NCH && !any_trigger; c++) {
                dma_channel_hw_t *h = &r->ch[c], *o = &g_pub.ch[c];
                if (h->ctrl_trig != o->ctrl_trig || h->al1_transfer_count_trig != o->al1_transfer_count_trig ||
                    h->al2_write_addr_trig != o->al2_write_addr_trig || h->al3_read_addr_trig != o->al3_read_addr_trig)
                        any_trigger = true;
        }
        if (any_trigger)
                sim_pio_sync_now();

        if (r->intr != g_pub.intr)
                g_intr &= ~r->intr;
        for (unsigned n = 0; n < NIRQ; n++) {
                dma_irq_ctrl_hw_t *h = &r->irq_ctrl[n], *o = &g_pub.irq_ctrl[n];
                if (h->ints != o->ints)
                        g_intr &= ~h->ints;
                if (h->inte != o->inte)
                        g_inte[n] = h->inte;
                if (h->intf != o->intf)
                        g_intf[n] = h->intf;
                if ((g_intr & g_inte[n]) | g_intf[n])
                        if ((h->inte != o->inte) || (h->intf != o->intf))
                                sim_irq_raise(DMA_IRQ_0 + n);
        }
        for (unsigned t = 0; t < NUM_DMA_TIMERS; t++)
                if (r->timer[t] != g_pub.timer[t])
                        g_timer_frac[t] = r->timer[t];
        if (r->sniff_ctrl != g_pub.sniff_ctrl)
                g_sniff_ctrl = r->sniff_ctrl;
        if (r->sniff_data != g_pub.sniff_data)
                g_sniff_data = r->sniff_data;
        if (r->abort) {
                uint32_t m = r->abort;
                for (unsigned c = 0; c < NCH; c++)
                        if (m & (1u << c)) {
                                g_ch[c].busy = false;
                                g_work &= ~(1u << c);
                        }
                update_dreq_mask();
        }

        for (unsigned c = 0; c < NCH; c++) {
                dma_channel_hw_t *h = &r->ch[c], *o = &g_pub.ch[c];
                ch_t *ch = &g_ch[c];
                if (!memcmp((const void *)h, o, sizeof(*h)))
                        continue;
                g_touched |= 1u << c;
#define W(field) (h->field != o->field)
                if (W(read_addr))      ch->read_addr = h->read_addr;
                if (W(write_addr))     ch->write_addr = h->write_addr;
                if (W(transfer_count)) ch->reload = h->transfer_count;
                if (W(ctrl_trig)) {
                        ch->ctrl = h->ctrl_trig & CTRL_WRITABLE;
                        if (h->ctrl_trig) trigger(c); else null_trigger(c);
                }
                if (W(al1_ctrl))       ch->ctrl = h->al1_ctrl & CTRL_WRITABLE;
                if (W(al1_read_addr))  ch->read_addr = h->al1_read_addr;
                if (W(al1_write_addr)) ch->write_addr = h->al1_write_addr;
                if (W(al1_transfer_count_trig)) {
                        ch->reload = h->al1_transfer_count_trig;
                        if (ch->reload) trigger(c); else null_trigger(c);
                }
                if (W(al2_ctrl))           ch->ctrl = h->al2_ctrl & CTRL_WRITABLE;
                if (W(al2_transfer_count)) ch->reload = h->al2_transfer_count;
                if (W(al2_read_addr))      ch->read_addr = h->al2_read_addr;
                if (W(al2_write_addr_trig)) {
                        ch->write_addr = h->al2_write_addr_trig;
                        if (ch->write_addr) trigger(c); else null_trigger(c);
                }
                if (W(al3_ctrl))           ch->ctrl = h->al3_ctrl & CTRL_WRITABLE;
                if (W(al3_write_addr))     ch->write_addr = h->al3_write_addr;
                if (W(al3_transfer_count)) ch->reload = h->al3_transfer_count;
                if (W(al3_read_addr_trig)) {
                        ch->read_addr = h->al3_read_addr_trig;
                        if (ch->read_addr) trigger(c); else null_trigger(c);
                }
#undef W
        }
        if (r->multi_channel_trigger) {
                uint32_t m = r->multi_channel_trigger;
                for (unsigned c = 0; c < NCH; c++)
                        if (m & (1u << c))
                                trigger(c);
        }
        update_dreq_mask();
        process();
        bump();
}

void sim_dma_sync_regs(void)
{
        if (__atomic_load_n(&g_gen, __ATOMIC_ACQUIRE) == g_pub_gen && !regs_changed())
                return;
        sim_lock();
        ensure_init();
        if (regs_changed())
                apply_writes();
        refresh();
        sim_unlock();
}

/* Lock + init + apply pending register writes; the caller then acts on the model; leave() refreshes. */
static void enter(void)
{
        sim_lock();
        ensure_init();
        if (regs_changed())
                apply_writes();
}
static void leave(void)
{
        refresh();
        sim_unlock();
}

static unsigned irq_line(unsigned irq)
{
        unsigned n = irq >= DMA_IRQ_0 ? irq - DMA_IRQ_0 : irq;
        if (n >= NIRQ)
                sim_panic("DMA IRQ line %u", irq);
        return n;
}

bool sim_dma_irq_pending(unsigned irq)
{
        unsigned n = irq_line(irq);
        sim_lock();
        ensure_init();
        if (regs_changed())
                apply_writes();
        uint32_t pend = (g_intr & g_inte[n]) | g_intf[n];
        if (pend) {
                g_snap[n] = g_intr & g_inte[n];
                for (unsigned c = 0; c < NCH; c++)
                        g_snap_comp[n][c] = g_ch[c].completions;
        }
        refresh();
        sim_unlock();
        return pend != 0;
}

void sim_dma_isr_begin(unsigned irq)
{
        unsigned n = irq_line(irq);
        sim_lock();
        ensure_init();
        if (regs_changed())
                apply_writes();
        g_snap[n] = g_intr & g_inte[n];
        for (unsigned c = 0; c < NCH; c++)
                g_snap_comp[n][c] = g_ch[c].completions;
        refresh();
        sim_unlock();
}

void sim_dma_isr_done(unsigned irq)
{
        unsigned n = irq_line(irq);
        sim_lock();
        ensure_init();
        if (regs_changed())
                apply_writes();
        uint32_t m = g_snap[n];
        while (m) {
                unsigned c = (unsigned)__builtin_ctz(m);
                m &= m - 1u;
                if (g_ch[c].completions == g_snap_comp[n][c])
                        g_intr &= ~(1u << c);
        }
        g_snap[n] = 0;
        bump();
        refresh();
        sim_unlock();
}

/* ======================================================================================== firmware API */
static void check_ch(uint channel)
{
        if (channel >= NCH)
                sim_panic("DMA channel %u out of range", channel);
}

void dma_channel_claim(uint channel)
{
        check_ch(channel);
        enter();
        if (g_claimed & (1u << channel)) {
                leave();
                panic("DMA channel %u is already claimed", channel);
        }
        g_claimed |= 1u << channel;
        leave();
}

void dma_claim_mask(uint32_t channel_mask)
{
        for (uint i = 0; channel_mask; i++, channel_mask >>= 1u)
                if (channel_mask & 1u)
                        dma_channel_claim(i);
}

void dma_channel_unclaim(uint channel)
{
        check_ch(channel);
        enter();
        g_claimed &= ~(1u << channel);
        leave();
}

void dma_unclaim_mask(uint32_t channel_mask)
{
        for (uint i = 0; channel_mask; i++, channel_mask >>= 1u)
                if (channel_mask & 1u)
                        dma_channel_unclaim(i);
}

int dma_claim_unused_channel(bool required)
{
        enter();
        int r = -1;
        for (unsigned c = 0; c < NCH; c++)
                if (!(g_claimed & (1u << c))) {
                        g_claimed |= 1u << c;
                        r = (int)c;
                        break;
                }
        leave();
        if (r < 0 && required)
                panic("No DMA channels are available");
        return r;
}

bool dma_channel_is_claimed(uint channel)
{
        check_ch(channel);
        enter();
        bool v = (g_claimed >> channel) & 1u;
        leave();
        return v;
}

dma_channel_config_t dma_get_channel_config(uint channel)
{
        check_ch(channel);
        enter();
        dma_channel_config_t c = { g_ch[channel].ctrl };
        leave();
        return c;
}

void dma_channel_set_config(uint channel, const dma_channel_config_t *config, bool trigger_now)
{
        check_ch(channel);
        if (trigger_now)
                sim_pio_sync_now();
        enter();
        g_touched |= 1u << channel;
        g_ch[channel].ctrl = config->ctrl & CTRL_WRITABLE;
        if (trigger_now) {
                if (config->ctrl)
                        trigger(channel);
                else
                        null_trigger(channel);
        }
        update_dreq_mask();
        process();
        leave();
}

void dma_channel_set_read_addr(uint channel, const volatile void *read_addr, bool trigger_now)
{
        check_ch(channel);
        if (trigger_now)
                sim_pio_sync_now();
        enter();
        g_touched |= 1u << channel;
        g_ch[channel].read_addr = (uintptr_t)read_addr;
        if (trigger_now) {
                if (read_addr)
                        trigger(channel);
                else
                        null_trigger(channel);
                process();
        }
        leave();
}

void dma_channel_set_write_addr(uint channel, volatile void *write_addr, bool trigger_now)
{
        check_ch(channel);
        if (trigger_now)
                sim_pio_sync_now();
        enter();
        g_touched |= 1u << channel;
        g_ch[channel].write_addr = (uintptr_t)write_addr;
        if (trigger_now) {
                if (write_addr)
                        trigger(channel);
                else
                        null_trigger(channel);
                process();
        }
        leave();
}

void dma_channel_set_transfer_count(uint channel, uint32_t encoded_transfer_count, bool trigger_now)
{
        check_ch(channel);
        if (trigger_now)
                sim_pio_sync_now();
        enter();
        g_touched |= 1u << channel;
        g_ch[channel].reload = encoded_transfer_count;
        if (trigger_now) {
                if (encoded_transfer_count)
                        trigger(channel);
                else
                        null_trigger(channel);
                process();
        }
        leave();
}

void dma_channel_configure(uint channel, const dma_channel_config_t *config, volatile void *write_addr,
                           const volatile void *read_addr, uint32_t encoded_transfer_count, bool trigger_now)
{
        dma_channel_set_read_addr(channel, read_addr, false);
        dma_channel_set_write_addr(channel, write_addr, false);
        dma_channel_set_transfer_count(channel, encoded_transfer_count, false);
        dma_channel_set_config(channel, config, trigger_now);
}

void dma_channel_transfer_from_buffer_now(uint channel, const volatile void *read_addr, uint32_t encoded_transfer_count)
{
        dma_channel_set_read_addr(channel, read_addr, false);
        dma_channel_set_transfer_count(channel, encoded_transfer_count, true);
}

void dma_channel_transfer_to_buffer_now(uint channel, volatile void *write_addr, uint32_t encoded_transfer_count)
{
        dma_channel_set_write_addr(channel, write_addr, false);
        dma_channel_set_transfer_count(channel, encoded_transfer_count, true);
}

void dma_start_channel_mask(uint32_t chan_mask)
{
        if (!chan_mask || chan_mask >= (1u << NCH))
                sim_panic("dma_start_channel_mask(0x%x)", chan_mask);
        sim_pio_sync_now();
        enter();
        for (unsigned c = 0; c < NCH; c++)
                if (chan_mask & (1u << c))
                        trigger(c);
        process();
        leave();
}

void dma_channel_abort(uint channel)
{
        check_ch(channel);
        sim_pio_sync_now();
        enter();
        g_ch[channel].busy = false;
        g_work &= ~(1u << channel);
        update_dreq_mask();
        bump();
        leave();
}

static void irq_enable_mask(unsigned n, uint32_t mask, bool enabled)
{
        enter();
        if (enabled)
                g_inte[n] |= mask;
        else
                g_inte[n] &= ~mask;
        if (g_intr & g_inte[n] & mask)
                sim_irq_raise(DMA_IRQ_0 + n);
        bump();
        leave();
}

void dma_channel_set_irq0_enabled(uint channel, bool enabled) { check_ch(channel); irq_enable_mask(0, 1u << channel, enabled); }
void dma_set_irq0_channel_mask_enabled(uint32_t channel_mask, bool enabled) { irq_enable_mask(0, channel_mask, enabled); }
void dma_channel_set_irq1_enabled(uint channel, bool enabled) { check_ch(channel); irq_enable_mask(1, 1u << channel, enabled); }
void dma_set_irq1_channel_mask_enabled(uint32_t channel_mask, bool enabled) { irq_enable_mask(1, channel_mask, enabled); }
void dma_irqn_set_channel_enabled(uint irq_index, uint channel, bool enabled)
{
        check_ch(channel);
        irq_enable_mask(irq_line(irq_index), 1u << channel, enabled);
}
void dma_irqn_set_channel_mask_enabled(uint irq_index, uint32_t channel_mask, bool enabled)
{
        irq_enable_mask(irq_line(irq_index), channel_mask, enabled);
}

bool dma_irqn_get_channel_status(uint irq_index, uint channel)
{
        unsigned n = irq_line(irq_index);
        check_ch(channel);
        enter();
        bool v = (((g_intr & g_inte[n]) | g_intf[n]) >> channel) & 1u;
        leave();
        return v;
}

void dma_irqn_acknowledge_channel(uint irq_index, uint channel)
{
        (void)irq_line(irq_index);
        check_ch(channel);
        enter();
        g_intr &= ~(1u << channel);
        bump();
        leave();
}

bool dma_channel_is_busy(uint channel)
{
        check_ch(channel);
        enter();
        bool v = g_ch[channel].busy;
        leave();
        return v;
}

void dma_sniffer_enable(uint channel, uint mode, bool force_channel_enable)
{
        enter();
        g_sniff_ctrl = (g_sniff_ctrl & ~0x7fu) | (channel << 1) | ((mode & 0xfu) << 5) | 1u;
        if (force_channel_enable)
                g_ch[channel].ctrl |= DMA_CH0_CTRL_TRIG_SNIFF_EN_BITS;
        leave();
}
void dma_sniffer_set_byte_swap_enabled(bool swap)
{
        enter();
        g_sniff_ctrl = swap ? (g_sniff_ctrl | (1u << 9)) : (g_sniff_ctrl & ~(1u << 9));
        leave();
}
void dma_sniffer_set_output_invert_enabled(bool invert)
{
        enter();
        g_sniff_ctrl = invert ? (g_sniff_ctrl | (1u << 11)) : (g_sniff_ctrl & ~(1u << 11));
        leave();
}
void dma_sniffer_set_output_reverse_enabled(bool reverse)
{
        enter();
        g_sniff_ctrl = reverse ? (g_sniff_ctrl | (1u << 10)) : (g_sniff_ctrl & ~(1u << 10));
        leave();
}
void dma_sniffer_disable(void)
{
        enter();
        g_sniff_ctrl = 0;
        leave();
}
void dma_sniffer_set_data_accumulator(uint32_t seed_value)
{
        enter();
        g_sniff_data = seed_value;
        leave();
}
uint32_t dma_sniffer_get_data_accumulator(void)
{
        enter();
        uint32_t v = g_sniff_data;
        leave();
        return v;
}

void dma_timer_claim(uint timer)
{
        enter();
        if (timer >= NUM_DMA_TIMERS || (g_timer_claimed & (1u << timer))) {
                leave();
                panic("DMA timer %u is already claimed", timer);
        }
        g_timer_claimed |= 1u << timer;
        leave();
}
void dma_timer_unclaim(uint timer)
{
        enter();
        g_timer_claimed &= ~(1u << timer);
        leave();
}
int dma_claim_unused_timer(bool required)
{
        enter();
        int r = -1;
        for (unsigned t = 0; t < NUM_DMA_TIMERS; t++)
                if (!(g_timer_claimed & (1u << t))) {
                        g_timer_claimed |= 1u << t;
                        r = (int)t;
                        break;
                }
        leave();
        if (r < 0 && required)
                panic("No DMA timers are available");
        return r;
}
bool dma_timer_is_claimed(uint timer)
{
        enter();
        bool v = (g_timer_claimed >> timer) & 1u;
        leave();
        return v;
}
void dma_timer_set_fraction(uint timer, uint16_t numerator, uint16_t denominator)
{
        enter();
        if (timer < NUM_DMA_TIMERS)
                g_timer_frac[timer] = ((uint32_t)numerator << 16) | denominator;
        leave();
}

void dma_channel_cleanup(uint channel)
{
        check_ch(channel);
        for (unsigned n = 0; n < NIRQ; n++)
                irq_enable_mask(n, 1u << channel, false);
        dma_channel_abort(channel);
        enter();
        g_intr &= ~(1u << channel);
        bump();
        leave();
}
