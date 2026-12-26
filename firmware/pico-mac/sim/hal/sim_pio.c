/*
 * Virtual board: PIO emulator (RP2350, PIO version 1: 3 blocks x 4 state machines, 32 instructions each,
 * GPIO base 0 or 16) plus the hardware/pio.h functions the firmware calls.
 *
 * Timing model
 *   clk_sys cycles are derived from simulated time (sim_clk_sys_hz()). Each SM has a free-running fractional
 *   divider: ticks(sys) = tick_base + floor((sys - div_base) * 256 / div256), restarted (phase 0) by
 *   pio_sm_clkdiv_restart(). sim_pio_run_until(now) executes, for every enabled SM, the ticks between where it
 *   stopped and ticks(sys(now)), capped at 2 ms of simulated time per catch-up (the excess is dropped and logged).
 *   A block with one enabled SM runs that SM in one go; a stalled instruction then stays stalled for the rest of
 *   the catch-up (nothing inside the run can release it) and the remaining cycles are skipped. A block with
 *   several enabled SMs runs them in lockstep, one clk_sys cycle at a time, lower SM first.
 *
 * Pins
 *   Each block has one 32-bit output-value latch and one output-enable latch (PIO-relative, bit n = GPIO
 *   gpiobase + n). OUT/SET/MOV/side-set write them (side-set after OUT/SET of the same instruction, so it wins;
 *   a higher-numbered SM writes after a lower one in the same cycle, so it wins). Changed bits are sent to
 *   sim_gpio_set_peri_out() right after the instruction; unchanged pins are never sent. Inputs read
 *   sim_pin_level(gpiobase + n) directly (the 2-cycle input synchroniser is not modelled).
 *
 * Locking: every public function takes sim_lock(). The firmware-facing functions first bring the PIO up to
 *   sim_now_ns() (sim_pio_sync_now) so that what they change or read is ordered correctly against SM execution.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "sim.h"
#include "sim_piodma.h"
#include "hardware/pio.h"

#define NPIO NUM_PIOS
#define NSM  NUM_PIO_STATE_MACHINES
#define CAP_NS 2000000ull               /* max simulated time per catch-up */

enum { DONE = 0, STALL = 1 };

struct pio_block;

typedef struct sm {
        /* raw registers (PIO-relative pins) */
        uint32_t clkdiv, execctrl, shiftctrl, pinctrl;
        /* decoded */
        uint32_t div256;                /* divider * 256 (256 .. 65536*256) */
        uint8_t  wrap_top, wrap_bottom;
        uint8_t  ss_count;              /* SIDESET_COUNT (includes the enable bit when SIDE_EN) */
        bool     ss_en, ss_pindir;
        uint32_t delay_mask;
        uint8_t  out_base, out_count, set_base, set_count, in_base, ss_base, jmp_pin;
        bool     in_right, out_right, autopush, autopull;
        uint8_t  push_thresh, pull_thresh;
        uint32_t in_mask;
        bool     inline_out_en, sticky;
        uint8_t  out_en_sel, status_sel, status_n;
        uint8_t  tx_depth, rx_depth;
        bool     rx_put, rx_get;
        /* state */
        bool     enabled;
        uint8_t  pc;
        uint32_t x, y, isr, osr;
        uint8_t  isr_count, osr_count;
        uint32_t delay;
        bool     exec_pending;
        uint16_t exec_instr;
        bool     irq_waiting;
        uint32_t txf[8], rxf[8];
        uint8_t  tx_head, tx_count, rx_head, rx_count;
        uint32_t rxreg[4];
        /* clock */
        uint64_t div_base, tick_base, tick;
        /* identity */
        uint8_t  idx;
        struct pio_block *p;
        uint32_t tx_dreq_bit, rx_dreq_bit;
        unsigned tx_dreq, rx_dreq;
} sm_t;

typedef struct pio_block {
        sm_t     sm[NSM];
        uint16_t imem[32];
        uint32_t used_mask;
        uint8_t  claimed;
        uint32_t gpiobase;
        uint32_t out, oe, pub_out, pub_oe;
        uint32_t irq_flags;
        uint32_t inte[2], intf[2];
        uint32_t fdebug;
        uint32_t input_sync_bypass;
        uint64_t sys_done;              /* clk_sys cycle up to which this block has been simulated */
        uint8_t  idx;
} pio_t;

pio_hw_t sim_pio_hw[NUM_PIOS];

static pio_t    g_pio[NPIO];
static bool     g_init;
static uint64_t g_sys;                  /* clk_sys cycles since start */
static uint64_t g_ns_last;
static uint64_t g_rem;                  /* remainder of ns * Hz / 1e9 */
static int      g_in_run;               /* protected by sim_lock */
static _Thread_local sm_t *g_cur_sm;    /* SM executing on this thread (for sim_pio_event_time_ns) */
static uint64_t g_total_cycles;
static uint64_t g_capped;

/* ======================================================================================== helpers */
static inline uint32_t rotl32(uint32_t v, unsigned r)
{
        r &= 31u;
        return r ? (v << r) | (v >> (32u - r)) : v;
}
static inline uint32_t mask_n(unsigned n) { return n >= 32 ? 0xffffffffu : ((1u << n) - 1u); }
static inline uint32_t bitrev32(uint32_t v)
{
        v = ((v >> 1) & 0x55555555u) | ((v & 0x55555555u) << 1);
        v = ((v >> 2) & 0x33333333u) | ((v & 0x33333333u) << 2);
        v = ((v >> 4) & 0x0f0f0f0fu) | ((v & 0x0f0f0f0fu) << 4);
        v = ((v >> 8) & 0x00ff00ffu) | ((v & 0x00ff00ffu) << 8);
        return (v >> 16) | (v << 16);
}

static pio_t *blk(PIO pio)
{
        unsigned i = PIO_NUM(pio);
        if (i >= NPIO)
                sim_panic("PIO: bad instance %p", (void *)pio);
        return &g_pio[i];
}
static sm_t *smp(PIO pio, uint sm)
{
        if (sm >= NSM)
                sim_panic("PIO: bad state machine %u", sm);
        return &blk(pio)->sm[sm];
}

static void sm_decode(sm_t *s);

static void ensure_init(void)
{
        if (g_init)
                return;
        g_init = true;
        for (unsigned i = 0; i < NPIO; i++) {
                pio_t *p = &g_pio[i];
                memset(p, 0, sizeof(*p));
                p->idx = (uint8_t)i;
                for (unsigned j = 0; j < 32; j++)
                        p->imem[j] = 0;         /* jmp 0 */
                for (unsigned j = 0; j < NSM; j++) {
                        sm_t *s = &p->sm[j];
                        s->idx = (uint8_t)j;
                        s->p = p;
                        s->clkdiv = 1u << PIO_SM0_CLKDIV_INT_LSB;
                        s->execctrl = 31u << PIO_SM0_EXECCTRL_WRAP_TOP_LSB;
                        s->shiftctrl = PIO_SM0_SHIFTCTRL_IN_SHIFTDIR_BITS | PIO_SM0_SHIFTCTRL_OUT_SHIFTDIR_BITS;
                        s->pinctrl = 5u << PIO_SM0_PINCTRL_SET_COUNT_LSB;
                        s->div256 = 256;
                        s->osr_count = 32;
                        s->tx_dreq = DREQ_PIO0_TX0 + j + i * (DREQ_PIO1_TX0 - DREQ_PIO0_TX0);
                        s->rx_dreq = s->tx_dreq + NSM;
                        s->tx_dreq_bit = 1u << s->tx_dreq;
                        s->rx_dreq_bit = 1u << s->rx_dreq;
                        sm_decode(s);
                }
        }
}

static void advance_clock(uint64_t now_ns)
{
        if (now_ns <= g_ns_last)
                return;
        uint64_t d = now_ns - g_ns_last;
        unsigned __int128 num = (unsigned __int128)d * sim_clk_sys_hz() + g_rem;
        g_sys += (uint64_t)(num / 1000000000u);
        g_rem = (uint64_t)(num % 1000000000u);
        g_ns_last = now_ns;
}

static inline uint64_t ticks_at(const sm_t *s, uint64_t sys)
{
        if (sys <= s->div_base)
                return s->tick_base;
        return s->tick_base + ((sys - s->div_base) << 8) / s->div256;
}

static void sm_rebase(sm_t *s)
{
        s->tick_base = ticks_at(s, g_sys);
        s->div_base = g_sys;
}

/* ======================================================================================== FIFOs */
static inline bool tx_push(sm_t *s, uint32_t w)
{
        if (s->tx_count >= s->tx_depth)
                return false;
        s->txf[(s->tx_head + s->tx_count) & 7u] = w;
        s->tx_count++;
        return true;
}
static inline uint32_t tx_pop(sm_t *s)
{
        uint32_t w = s->txf[s->tx_head];
        s->tx_head = (s->tx_head + 1u) & 7u;
        s->tx_count--;
        if (sim_dma_pio_dreq_mask & s->tx_dreq_bit)
                sim_dma_dreq_kick(s->tx_dreq);
        return w;
}
static inline bool rx_full(const sm_t *s) { return s->rx_count >= s->rx_depth; }
static inline void rx_push(sm_t *s, uint32_t w)
{
        s->rxf[(s->rx_head + s->rx_count) & 7u] = w;
        s->rx_count++;
        if (sim_dma_pio_dreq_mask & s->rx_dreq_bit)
                sim_dma_dreq_kick(s->rx_dreq);
}
static inline uint32_t rx_pop(sm_t *s)
{
        uint32_t w = s->rxf[s->rx_head];
        s->rx_head = (s->rx_head + 1u) & 7u;
        s->rx_count--;
        return w;
}
static void fifos_clear(sm_t *s)
{
        s->tx_head = s->tx_count = 0;
        s->rx_head = s->rx_count = 0;
}

/* ======================================================================================== pins */
static void publish(pio_t *p)
{
        uint32_t d = (p->out ^ p->pub_out) | (p->oe ^ p->pub_oe);
        if (!d)
                return;
        p->pub_out = p->out;
        p->pub_oe = p->oe;
        while (d) {
                unsigned b = (unsigned)__builtin_ctz(d);
                d &= d - 1u;
                unsigned gpio = p->gpiobase + b;
                if (gpio < SIM_NUM_GPIO)
                        sim_gpio_set_peri_out((int)gpio, (enum sim_peri)(SIM_PERI_PIO0 + p->idx),
                                              (int)((p->out >> b) & 1u), (int)((p->oe >> b) & 1u));
        }
}

static inline void pins_write(pio_t *p, unsigned base, unsigned count, uint32_t v)
{
        uint32_t m = rotl32(mask_n(count), base);
        p->out = (p->out & ~m) | (rotl32(v & mask_n(count), base) & m);
}
static inline void dirs_write(pio_t *p, unsigned base, unsigned count, uint32_t v)
{
        uint32_t m = rotl32(mask_n(count), base);
        p->oe = (p->oe & ~m) | (rotl32(v & mask_n(count), base) & m);
}
static inline uint32_t pin_in(const pio_t *p, unsigned rel)
{
        unsigned gpio = p->gpiobase + (rel & 31u);
        return gpio < SIM_NUM_GPIO ? (sim_pin_level((int)gpio) ? 1u : 0u) : 0u;
}
static uint32_t pins_in(const pio_t *p, const sm_t *s)
{
        uint32_t v = 0;
        uint32_t m = s->in_mask;
        for (unsigned i = 0; i < 32 && (m >> i); i++)
                v |= pin_in(p, s->in_base + i) << i;
        return v & m;
}

/* ======================================================================================== config decode */
static void sm_decode(sm_t *s)
{
        uint32_t ci = s->clkdiv >> PIO_SM0_CLKDIV_INT_LSB;
        uint32_t cf = (s->clkdiv & PIO_SM0_CLKDIV_FRAC_BITS) >> PIO_SM0_CLKDIV_FRAC_LSB;
        uint32_t div = ci ? (ci << 8) + cf : (65536u << 8);
        if (div != s->div256) {
                sm_rebase(s);
                s->div256 = div;
        }
        uint32_t e = s->execctrl;
        s->wrap_top = (uint8_t)((e & PIO_SM0_EXECCTRL_WRAP_TOP_BITS) >> PIO_SM0_EXECCTRL_WRAP_TOP_LSB);
        s->wrap_bottom = (uint8_t)((e & PIO_SM0_EXECCTRL_WRAP_BOTTOM_BITS) >> PIO_SM0_EXECCTRL_WRAP_BOTTOM_LSB);
        s->ss_en = (e & PIO_SM0_EXECCTRL_SIDE_EN_BITS) != 0;
        s->ss_pindir = (e & PIO_SM0_EXECCTRL_SIDE_PINDIR_BITS) != 0;
        s->jmp_pin = (uint8_t)((e & PIO_SM0_EXECCTRL_JMP_PIN_BITS) >> PIO_SM0_EXECCTRL_JMP_PIN_LSB);
        s->out_en_sel = (uint8_t)((e & PIO_SM0_EXECCTRL_OUT_EN_SEL_BITS) >> PIO_SM0_EXECCTRL_OUT_EN_SEL_LSB);
        s->inline_out_en = (e & PIO_SM0_EXECCTRL_INLINE_OUT_EN_BITS) != 0;
        s->sticky = (e & PIO_SM0_EXECCTRL_OUT_STICKY_BITS) != 0;
        s->status_sel = (uint8_t)((e & PIO_SM0_EXECCTRL_STATUS_SEL_BITS) >> PIO_SM0_EXECCTRL_STATUS_SEL_LSB);
        s->status_n = (uint8_t)((e & PIO_SM0_EXECCTRL_STATUS_N_BITS) >> PIO_SM0_EXECCTRL_STATUS_N_LSB);

        uint32_t sh = s->shiftctrl;
        bool jtx = (sh & PIO_SM0_SHIFTCTRL_FJOIN_TX_BITS) != 0;
        bool jrx = (sh & PIO_SM0_SHIFTCTRL_FJOIN_RX_BITS) != 0;
        s->rx_put = (sh & PIO_SM0_SHIFTCTRL_FJOIN_RX_PUT_BITS) != 0;
        s->rx_get = (sh & PIO_SM0_SHIFTCTRL_FJOIN_RX_GET_BITS) != 0;
        uint32_t pt = (sh & PIO_SM0_SHIFTCTRL_PULL_THRESH_BITS) >> PIO_SM0_SHIFTCTRL_PULL_THRESH_LSB;
        uint32_t ut = (sh & PIO_SM0_SHIFTCTRL_PUSH_THRESH_BITS) >> PIO_SM0_SHIFTCTRL_PUSH_THRESH_LSB;
        s->pull_thresh = (uint8_t)(pt ? pt : 32);
        s->push_thresh = (uint8_t)(ut ? ut : 32);
        s->out_right = (sh & PIO_SM0_SHIFTCTRL_OUT_SHIFTDIR_BITS) != 0;
        s->in_right = (sh & PIO_SM0_SHIFTCTRL_IN_SHIFTDIR_BITS) != 0;
        s->autopull = (sh & PIO_SM0_SHIFTCTRL_AUTOPULL_BITS) != 0;
        s->autopush = (sh & PIO_SM0_SHIFTCTRL_AUTOPUSH_BITS) != 0;
        uint32_t ic = (sh & PIO_SM0_SHIFTCTRL_IN_COUNT_BITS) >> PIO_SM0_SHIFTCTRL_IN_COUNT_LSB;
        s->in_mask = mask_n(ic ? ic : 32);
        s->tx_depth = jtx ? 8 : (jrx ? 0 : 4);
        s->rx_depth = jrx ? 8 : ((jtx || s->rx_put || s->rx_get) ? 0 : 4);

        uint32_t pc = s->pinctrl;
        uint32_t ssc = (pc & PIO_SM0_PINCTRL_SIDESET_COUNT_BITS) >> PIO_SM0_PINCTRL_SIDESET_COUNT_LSB;
        s->ss_count = (uint8_t)(ssc > 5 ? 5 : ssc);
        s->delay_mask = mask_n(5u - s->ss_count);
        s->set_count = (uint8_t)((pc & PIO_SM0_PINCTRL_SET_COUNT_BITS) >> PIO_SM0_PINCTRL_SET_COUNT_LSB);
        s->out_count = (uint8_t)((pc & PIO_SM0_PINCTRL_OUT_COUNT_BITS) >> PIO_SM0_PINCTRL_OUT_COUNT_LSB);
        s->in_base = (uint8_t)((pc & PIO_SM0_PINCTRL_IN_BASE_BITS) >> PIO_SM0_PINCTRL_IN_BASE_LSB);
        s->ss_base = (uint8_t)((pc & PIO_SM0_PINCTRL_SIDESET_BASE_BITS) >> PIO_SM0_PINCTRL_SIDESET_BASE_LSB);
        s->set_base = (uint8_t)((pc & PIO_SM0_PINCTRL_SET_BASE_BITS) >> PIO_SM0_PINCTRL_SET_BASE_LSB);
        s->out_base = (uint8_t)((pc & PIO_SM0_PINCTRL_OUT_BASE_BITS) >> PIO_SM0_PINCTRL_OUT_BASE_LSB);
}

static void sm_set_shiftctrl(sm_t *s, uint32_t v)
{
        const uint32_t joins = PIO_SM0_SHIFTCTRL_FJOIN_TX_BITS | PIO_SM0_SHIFTCTRL_FJOIN_RX_BITS |
                               PIO_SM0_SHIFTCTRL_FJOIN_RX_PUT_BITS | PIO_SM0_SHIFTCTRL_FJOIN_RX_GET_BITS;
        if ((s->shiftctrl ^ v) & joins)
                fifos_clear(s);         /* changing the FIFO join flushes the FIFOs */
        s->shiftctrl = v;
}

static void sm_restart(sm_t *s)
{
        s->isr = 0;
        s->isr_count = 0;
        s->osr_count = 32;              /* OSR empty: the first OUT/autopull takes a word from the FIFO */
        s->delay = 0;
        s->irq_waiting = false;
        s->exec_pending = false;
}

/* ======================================================================================== mirrors */
static void mirror(pio_t *p)
{
        pio_hw_t *h = &sim_pio_hw[p->idx];
        uint32_t ctrl = 0, fstat = 0, flevel = 0;
        for (unsigned j = 0; j < NSM; j++) {
                sm_t *s = &p->sm[j];
                if (s->enabled)
                        ctrl |= 1u << j;
                if (s->rx_count >= s->rx_depth) fstat |= 1u << (PIO_FSTAT_RXFULL_LSB + j);
                if (!s->rx_count)               fstat |= 1u << (PIO_FSTAT_RXEMPTY_LSB + j);
                if (s->tx_count >= s->tx_depth) fstat |= 1u << (PIO_FSTAT_TXFULL_LSB + j);
                if (!s->tx_count)               fstat |= 1u << (PIO_FSTAT_TXEMPTY_LSB + j);
                flevel |= ((uint32_t)(s->tx_count & 15u) | ((uint32_t)(s->rx_count & 15u) << 4)) << (8 * j);
                h->sm[j].clkdiv = s->clkdiv;
                h->sm[j].execctrl = s->execctrl | (s->exec_pending ? PIO_SM0_EXECCTRL_EXEC_STALLED_BITS : 0);
                h->sm[j].shiftctrl = s->shiftctrl;
                h->sm[j].pinctrl = s->pinctrl;
                *(volatile uint32_t *)&h->sm[j].addr = s->pc;
        }
        h->ctrl = ctrl;
        *(volatile uint32_t *)&h->fstat = fstat;
        *(volatile uint32_t *)&h->flevel = flevel;
        h->fdebug = p->fdebug;
        h->irq = p->irq_flags;
        h->gpiobase = p->gpiobase;
        h->input_sync_bypass = p->input_sync_bypass;
        *(volatile uint32_t *)&h->dbg_padout = p->out;
        *(volatile uint32_t *)&h->dbg_padoe = p->oe;
        *(volatile uint32_t *)&h->dbg_cfginfo = (1u << 28) | (32u << 16) | (4u << 8) | 8u; /* v1, 32 instr, 4 SM, 8 deep */
        for (unsigned j = 0; j < 32; j++)
                h->instr_mem[j] = p->imem[j];
        for (unsigned i = 0; i < 2; i++) {
                h->irq_ctrl[i].inte = p->inte[i];
                h->irq_ctrl[i].intf = p->intf[i];
                *(volatile uint32_t *)&h->irq_ctrl[i].ints = (p->irq_flags << 8) & (p->inte[i] | p->intf[i]);
        }
        *(volatile uint32_t *)&h->intr = p->irq_flags << 8;
}

/* ======================================================================================== IRQ flags */
static pio_t *irq_target(pio_t *p, const sm_t *s, uint32_t idx, uint32_t *bit)
{
        uint32_t mode = (idx >> 3) & 3u, num = idx & 7u;
        pio_t *t = p;
        if (mode == 2)
                num = (num & 4u) | ((num + s->idx) & 3u);
        else if (mode == 1)
                t = &g_pio[(p->idx + NPIO - 1) % NPIO];
        else if (mode == 3)
                t = &g_pio[(p->idx + 1) % NPIO];
        *bit = 1u << num;
        return t;
}

static void irq_flags_set(pio_t *t, uint32_t bit)
{
        t->irq_flags |= bit;
        for (unsigned i = 0; i < 2; i++)
                if ((t->inte[i] | t->intf[i]) & (bit << 8))
                        sim_irq_raise(PIO0_IRQ_0 + 2u * t->idx + i);
}

/* ======================================================================================== execution */
static inline uint32_t osr_shift_out(sm_t *s, unsigned n)
{
        uint32_t d;
        if (n >= 32) {
                d = s->osr;
                s->osr = 0;
        } else if (s->out_right) {
                d = s->osr & mask_n(n);
                s->osr >>= n;
        } else {
                d = s->osr >> (32 - n);
                s->osr <<= n;
        }
        unsigned c = s->osr_count + n;
        s->osr_count = (uint8_t)(c > 32 ? 32 : c);
        return d;
}

static inline void isr_shift_in(sm_t *s, uint32_t d, unsigned n)
{
        if (n >= 32)
                s->isr = d;
        else if (s->in_right)
                s->isr = (s->isr >> n) | ((d & mask_n(n)) << (32 - n));
        else
                s->isr = (s->isr << n) | (d & mask_n(n));
        unsigned c = s->isr_count + n;
        s->isr_count = (uint8_t)(c > 32 ? 32 : c);
}

static uint32_t mov_status(pio_t *p, sm_t *s)
{
        bool c;
        switch (s->status_sel) {
        case 0: c = s->tx_count < s->status_n; break;
        case 1: c = s->rx_count < s->status_n; break;
        case 2: {
                uint32_t bit;
                pio_t *t = irq_target(p, s, s->status_n, &bit);
                c = (t->irq_flags & bit) != 0;
                break;
        }
        default: c = false; break;
        }
        return c ? 0xffffffffu : 0u;
}

/* Execute one SM cycle that is not a delay cycle. Returns DONE or STALL. */
static int exec_one(pio_t *p, sm_t *s)
{
        const bool from_exec = s->exec_pending;
        const uint32_t ins = from_exec ? s->exec_instr : p->imem[s->pc];
        bool jumped = false, sched_exec = false;
        int r = DONE;

        /* Autopull refills an empty OSR whenever the TX FIFO has data (checked at each instruction). */
        if (s->autopull && s->osr_count >= s->pull_thresh && s->tx_count) {
                s->osr = tx_pop(s);
                s->osr_count = 0;
        }

        switch (ins >> 13) {
        case 0: { /* JMP */
                bool take;
                switch ((ins >> 5) & 7u) {
                case 0: take = true; break;
                case 1: take = s->x == 0; break;
                case 2: take = s->x != 0; s->x--; break;
                case 3: take = s->y == 0; break;
                case 4: take = s->y != 0; s->y--; break;
                case 5: take = s->x != s->y; break;
                case 6: take = pin_in(p, s->jmp_pin) != 0; break;
                default: take = s->osr_count < s->pull_thresh; break;
                }
                if (take) {
                        s->pc = (uint8_t)(ins & 31u);
                        jumped = true;
                }
                break;
        }
        case 1: { /* WAIT */
                uint32_t pol = (ins >> 7) & 1u, idx = ins & 31u, lvl;
                switch ((ins >> 5) & 3u) {
                case 0: {
                        unsigned gpio = p->gpiobase + idx;
                        lvl = gpio < SIM_NUM_GPIO ? (sim_pin_level((int)gpio) ? 1u : 0u) : 0u;
                        break;
                }
                case 1: lvl = pin_in(p, s->in_base + idx); break;
                case 2: {
                        uint32_t bit;
                        pio_t *t = irq_target(p, s, idx, &bit);
                        if (pol) {
                                if (t->irq_flags & bit) {
                                        t->irq_flags &= ~bit;
                                        lvl = 1;
                                } else {
                                        lvl = 0;
                                }
                        } else {
                                lvl = (t->irq_flags & bit) ? 1u : 0u;
                        }
                        break;
                }
                default: lvl = pin_in(p, s->jmp_pin + (idx & 3u)); break;
                }
                if (lvl != pol)
                        r = STALL;
                break;
        }
        case 2: { /* IN */
                unsigned n = ins & 31u;
                uint32_t d;
                if (!n)
                        n = 32;
                if (s->autopush && s->isr_count + n >= s->push_thresh && rx_full(s)) {
                        p->fdebug |= 1u << (PIO_FDEBUG_RXSTALL_LSB + s->idx);
                        r = STALL;
                        break;
                }
                switch ((ins >> 5) & 7u) {
                case 0: d = pins_in(p, s); break;
                case 1: d = s->x; break;
                case 2: d = s->y; break;
                case 6: d = s->isr; break;
                case 7: d = s->osr; break;
                default: d = 0; break;
                }
                isr_shift_in(s, d, n);
                if (s->autopush && s->isr_count >= s->push_thresh) {
                        rx_push(s, s->isr);
                        s->isr = 0;
                        s->isr_count = 0;
                }
                break;
        }
        case 3: { /* OUT */
                unsigned n = ins & 31u;
                if (!n)
                        n = 32;
                if (s->autopull && s->osr_count >= s->pull_thresh) {
                        /* refill was tried above: the FIFO is empty */
                        p->fdebug |= 1u << (PIO_FDEBUG_TXSTALL_LSB + s->idx);
                        r = STALL;
                        break;
                }
                uint32_t d = osr_shift_out(s, n);
                switch ((ins >> 5) & 7u) {
                case 0:
                        if (!s->inline_out_en || ((d >> s->out_en_sel) & 1u))
                                pins_write(p, s->out_base, s->out_count, d);
                        break;
                case 1: s->x = d; break;
                case 2: s->y = d; break;
                case 3: break;
                case 4:
                        if (!s->inline_out_en || ((d >> s->out_en_sel) & 1u))
                                dirs_write(p, s->out_base, s->out_count, d);
                        break;
                case 5: s->pc = (uint8_t)(d & 31u); jumped = true; break;
                case 6: s->isr = d; s->isr_count = (uint8_t)n; break;
                default:
                        s->exec_instr = (uint16_t)d;
                        sched_exec = true;
                        break;
                }
                break;
        }
        case 4: { /* PUSH / PULL / MOV rxfifo */
                if (ins & 0x10u) {
                        unsigned i = (ins & 8u) ? (ins & 3u) : (s->y & 3u);
                        if (!(ins & 0x80u)) {
                                if (s->rx_put)
                                        s->rxreg[i] = s->isr;
                        } else {
                                if (s->rx_get) {
                                        s->osr = s->rxreg[i];
                                        s->osr_count = 0;
                                }
                        }
                        break;
                }
                bool cond = (ins & 0x40u) != 0, block = (ins & 0x20u) != 0;
                if (!(ins & 0x80u)) { /* PUSH */
                        if (cond && s->isr_count < s->push_thresh)
                                break;
                        if (rx_full(s)) {
                                p->fdebug |= 1u << (PIO_FDEBUG_RXSTALL_LSB + s->idx);
                                if (block) {
                                        r = STALL;
                                        break;
                                }
                        } else {
                                rx_push(s, s->isr);
                        }
                        s->isr = 0;
                        s->isr_count = 0;
                } else { /* PULL */
                        if (s->autopull && s->osr_count == 0)
                                break;  /* with autopull, PULL is a no-op while the OSR is full */
                        if (cond && s->osr_count < s->pull_thresh)
                                break;
                        if (!s->tx_count) {
                                p->fdebug |= 1u << (PIO_FDEBUG_TXSTALL_LSB + s->idx);
                                if (block) {
                                        r = STALL;
                                        break;
                                }
                                s->osr = s->x;
                        } else {
                                s->osr = tx_pop(s);
                        }
                        s->osr_count = 0;
                }
                break;
        }
        case 5: { /* MOV */
                uint32_t v;
                switch (ins & 7u) {
                case 0: v = pins_in(p, s); break;
                case 1: v = s->x; break;
                case 2: v = s->y; break;
                case 5: v = mov_status(p, s); break;
                case 6: v = s->isr; break;
                case 7: v = s->osr; break;
                default: v = 0; break;
                }
                switch ((ins >> 3) & 3u) {
                case 1: v = ~v; break;
                case 2: v = bitrev32(v); break;
                default: break;
                }
                switch ((ins >> 5) & 7u) {
                case 0: pins_write(p, s->out_base, s->out_count, v); break;
                case 1: s->x = v; break;
                case 2: s->y = v; break;
                case 3: dirs_write(p, s->out_base, s->out_count, v); break;
                case 4: s->exec_instr = (uint16_t)v; sched_exec = true; break;
                case 5: s->pc = (uint8_t)(v & 31u); jumped = true; break;
                case 6: s->isr = v; s->isr_count = 0; break;
                default: s->osr = v; s->osr_count = 0; break;
                }
                break;
        }
        case 6: { /* IRQ */
                uint32_t bit;
                pio_t *t = irq_target(p, s, ins & 31u, &bit);
                if (ins & 0x40u) {
                        t->irq_flags &= ~bit;
                } else if (s->irq_waiting) {
                        if (t->irq_flags & bit)
                                r = STALL;
                        else
                                s->irq_waiting = false;
                } else {
                        irq_flags_set(t, bit);
                        if (ins & 0x20u) {
                                s->irq_waiting = true;
                                r = STALL;
                        }
                }
                break;
        }
        default: { /* SET */
                uint32_t d = ins & 31u;
                switch ((ins >> 5) & 7u) {
                case 0: pins_write(p, s->set_base, s->set_count, d); break;
                case 1: s->x = d; break;
                case 2: s->y = d; break;
                case 4: dirs_write(p, s->set_base, s->set_count, d); break;
                default: break;
                }
                break;
        }
        }

        /* Side-set: applied on the instruction's first cycle even if it stalls; wins over OUT/SET. */
        if (s->ss_count) {
                uint32_t side = ((ins >> 8) & 31u) >> (5u - s->ss_count);
                unsigned nb = s->ss_count;
                bool apply = true;
                if (s->ss_en) {
                        nb--;
                        apply = (side >> nb) & 1u;
                }
                if (apply && nb) {
                        if (s->ss_pindir)
                                dirs_write(p, s->ss_base, nb, side);
                        else
                                pins_write(p, s->ss_base, nb, side);
                }
        }
        if ((p->out ^ p->pub_out) | (p->oe ^ p->pub_oe))
                publish(p);

        if (r == STALL)
                return STALL;

        if (sched_exec) {
                s->exec_pending = true; /* runs next cycle; the delay of the OUT/MOV EXEC itself is ignored */
        } else {
                if (from_exec)
                        s->exec_pending = false;
                s->delay = (ins >> 8) & s->delay_mask;
        }
        if (!jumped && !from_exec)
                s->pc = (s->pc == s->wrap_top) ? s->wrap_bottom : (uint8_t)((s->pc + 1u) & 31u);
        return DONE;
}

/* Run one SM for n ticks; it is the only enabled SM of its block, so a stall lasts to the end of the run. */
static void run_single(pio_t *p, sm_t *s, uint64_t n)
{
        g_cur_sm = s;
        g_total_cycles += n;
        while (n) {
                if (s->delay) {
                        uint64_t d = s->delay < n ? s->delay : n;
                        s->delay -= (uint32_t)d;
                        s->tick += d;
                        n -= d;
                        continue;
                }
                s->tick++;
                n--;
                if (exec_one(p, s) == STALL) {
                        s->tick += n;
                        n = 0;
                }
        }
        g_cur_sm = NULL;
}

static uint64_t cap_ticks(const sm_t *s)
{
        uint64_t cap_sys = (uint64_t)(((unsigned __int128)CAP_NS * sim_clk_sys_hz()) / 1000000000u);
        return (cap_sys << 8) / s->div256;
}

static void note_capped(pio_t *p, unsigned smi, uint64_t dropped_ticks)
{
        g_capped++;
        if (g_capped <= 10 || (g_capped % 1000) == 0)
                sim_log("pio", "catch-up capped at 2 ms: pio%u sm%u dropped %" PRIu64 " SM cycles (%" PRIu64 " caps so far)",
                        p->idx, smi, dropped_ticks, g_capped);
}

static void run_block(pio_t *p)
{
        unsigned nen = 0, last = 0;
        for (unsigned j = 0; j < NSM; j++)
                if (p->sm[j].enabled) {
                        nen++;
                        last = j;
                }
        if (nen <= 1)
                p->sys_done = g_sys;
        if (!nen)
                return;
        if (nen == 1) {
                sm_t *s = &p->sm[last];
                uint64_t target = ticks_at(s, g_sys);
                if (target <= s->tick)
                        return;
                uint64_t n = target - s->tick, cap = cap_ticks(s);
                if (n > cap) {
                        note_capped(p, last, n - cap);
                        s->tick = target - cap;
                        n = cap;
                }
                run_single(p, s, n);
                return;
        }
        /* Lockstep: one clk_sys cycle at a time, from where this block stopped. */
        uint64_t sys0 = g_sys, cap_sys = (uint64_t)(((unsigned __int128)CAP_NS * sim_clk_sys_hz()) / 1000000000u);
        uint64_t from = p->sys_done < sys0 ? p->sys_done : sys0;
        if (sys0 - from > cap_sys) {
                from = sys0 - cap_sys;
                for (unsigned j = 0; j < NSM; j++) {
                        sm_t *s = &p->sm[j];
                        if (s->enabled && ticks_at(s, from) > s->tick) {
                                note_capped(p, j, ticks_at(s, from) - s->tick);
                                s->tick = ticks_at(s, from);
                        }
                }
        }
        for (uint64_t sys = from + 1; sys <= sys0; sys++) {
                for (unsigned j = 0; j < NSM; j++) {
                        sm_t *s = &p->sm[j];
                        if (!s->enabled)
                                continue;
                        uint64_t t = (s->div256 == 256 && sys > s->div_base) ? s->tick_base + (sys - s->div_base)
                                                                              : ticks_at(s, sys);
                        while (s->tick < t) {
                                s->tick++;
                                g_total_cycles++;
                                if (s->delay) {
                                        s->delay--;
                                        continue;
                                }
                                g_cur_sm = s;
                                exec_one(p, s);
                        }
                }
        }
        g_cur_sm = NULL;
        p->sys_done = sys0;
}

static void run_all(uint64_t now_ns)
{
        g_in_run++;
        advance_clock(now_ns);
        for (unsigned i = 0; i < NPIO; i++)
                run_block(&g_pio[i]);
        g_in_run--;
}

/* ======================================================================================== sim.h interface */
void sim_pio_run_until(uint64_t now_ns)
{
        sim_lock();
        ensure_init();
        if (!g_in_run)
                run_all(now_ns);
        sim_unlock();
}

void sim_pio_sync_now(void)
{
        sim_lock();
        ensure_init();
        if (!g_in_run)
                run_all(sim_now_ns());
        sim_unlock();
}

bool sim_pio_txf_push(unsigned pio_index, unsigned sm, uint32_t word)
{
        bool ok = false;
        if (pio_index >= NPIO || sm >= NSM)
                return false;
        sim_lock();
        ensure_init();
        ok = tx_push(&g_pio[pio_index].sm[sm], word);
        sim_unlock();
        return ok;
}

unsigned sim_pio_txf_level(unsigned pio_index, unsigned sm)
{
        if (pio_index >= NPIO || sm >= NSM)
                return 0;
        ensure_init();
        return g_pio[pio_index].sm[sm].tx_count;
}

unsigned sim_pio_txf_depth(unsigned pio_index, unsigned sm)
{
        if (pio_index >= NPIO || sm >= NSM)
                return 0;
        ensure_init();
        return g_pio[pio_index].sm[sm].tx_depth;
}

bool sim_pio_txf_addr(const volatile void *addr, unsigned *pio_index, unsigned *sm)
{
        for (unsigned i = 0; i < NPIO; i++)
                for (unsigned j = 0; j < NSM; j++)
                        if (addr == (const volatile void *)&sim_pio_hw[i].txf[j]) {
                                if (pio_index) *pio_index = i;
                                if (sm) *sm = j;
                                return true;
                        }
        return false;
}

bool sim_pio_rxf_addr(const volatile void *addr, unsigned *pio_index, unsigned *sm)
{
        for (unsigned i = 0; i < NPIO; i++)
                for (unsigned j = 0; j < NSM; j++)
                        if (addr == (const volatile void *)&sim_pio_hw[i].rxf[j]) {
                                if (pio_index) *pio_index = i;
                                if (sm) *sm = j;
                                return true;
                        }
        return false;
}

bool sim_pio_rxf_pop(unsigned pio_index, unsigned sm, uint32_t *word)
{
        bool ok = false;
        if (pio_index >= NPIO || sm >= NSM)
                return false;
        sim_lock();
        ensure_init();
        sm_t *s = &g_pio[pio_index].sm[sm];
        if (s->rx_count) {
                *word = rx_pop(s);
                ok = true;
        }
        sim_unlock();
        return ok;
}

unsigned sim_pio_rxf_level(unsigned pio_index, unsigned sm)
{
        if (pio_index >= NPIO || sm >= NSM)
                return 0;
        ensure_init();
        return g_pio[pio_index].sm[sm].rx_count;
}

bool sim_pio_event_time_ns(uint64_t *t_ns)
{
        const sm_t *s = g_cur_sm;       /* only set on the thread that is running the PIO, with the lock held */
        if (!s)
                return false;
        uint64_t sys = s->div_base + (((s->tick - s->tick_base) * s->div256 + 255u) >> 8);
        if (sys > g_sys)
                sys = g_sys;
        uint32_t hz = sim_clk_sys_hz();
        uint64_t back = (uint64_t)(((unsigned __int128)(g_sys - sys) * 1000000000u) / (hz ? hz : 1u));
        *t_ns = back > g_ns_last ? 0 : g_ns_last - back;
        return true;
}

uint64_t sim_pio_total_sm_cycles(void) { return g_total_cycles; }
uint64_t sim_pio_capped_runs(void) { return g_capped; }

/* ======================================================================================== firmware API */
/* Lock + init + catch up to now. */
static void enter(void)
{
        sim_lock();
        ensure_init();
        if (!g_in_run)
                run_all(sim_now_ns());
}
static void leave(pio_t *p)
{
        if (p)
                mirror(p);
        sim_unlock();
}

uint pio_get_gpio_base(PIO pio)
{
        ensure_init();
        return blk(pio)->gpiobase;
}

static int set_gpio_base_unsafe(pio_t *p, uint gpio_base)
{
        if (gpio_base != 0 && gpio_base != 16)
                return PICO_ERROR_BAD_ALIGNMENT;
        if (p->used_mask)
                return PICO_ERROR_INVALID_STATE;
        if (p->gpiobase != gpio_base) {
                /* release the pads the block was driving at the old base, re-send at the new one */
                uint32_t d = p->pub_out | p->pub_oe;
                while (d) {
                        unsigned b = (unsigned)__builtin_ctz(d);
                        d &= d - 1u;
                        if (p->gpiobase + b < SIM_NUM_GPIO)
                                sim_gpio_set_peri_out((int)(p->gpiobase + b), (enum sim_peri)(SIM_PERI_PIO0 + p->idx), 0, 0);
                }
                p->gpiobase = gpio_base;
                p->pub_out = p->pub_oe = 0;
                publish(p);
        }
        return PICO_OK;
}

int pio_set_gpio_base(PIO pio, uint gpio_base)
{
        enter();
        pio_t *p = blk(pio);
        int rc = set_gpio_base_unsafe(p, gpio_base);
        leave(p);
        return rc;
}

/* pin field: stored 5-bit value + pinhi 5-bit range -> PIO-relative pin, or -1 if not reachable */
static int rel_pin(uint32_t stored, uint32_t hi, uint32_t base)
{
        if (hi == 31u)
                return (int)stored;
        int abs = (int)(hi * 16u + (stored & 15u));
        int rel = abs - (int)base;
        return (rel < 0 || rel > 31) ? -1 : rel;
}

int pio_sm_set_config(PIO pio, uint sm, const pio_sm_config *config)
{
        enter();
        pio_t *p = blk(pio);
        sm_t *s = smp(pio, sm);
        s->clkdiv = config->clkdiv;
        sm_set_shiftctrl(s, config->shiftctrl);
        static const unsigned pin_lsbs[4] = { PIO_SM0_PINCTRL_OUT_BASE_LSB, PIO_SM0_PINCTRL_SET_BASE_LSB,
                                              PIO_SM0_PINCTRL_SIDESET_BASE_LSB, PIO_SM0_PINCTRL_IN_BASE_LSB };
        uint32_t pinctrl = config->pinctrl, execctrl = config->execctrl;
        int rc = PICO_OK;
        for (unsigned k = 0; k < 4; k++) {
                unsigned lsb = pin_lsbs[k];
                int r = rel_pin((pinctrl >> lsb) & 31u, (config->pinhi >> lsb) & 31u, p->gpiobase);
                if (r < 0) {
                        rc = PICO_ERROR_BAD_ALIGNMENT;
                        break;
                }
                pinctrl = (pinctrl & ~(31u << lsb)) | ((uint32_t)r << lsb);
        }
        if (rc == PICO_OK) {
                int r = rel_pin((execctrl & PIO_SM0_EXECCTRL_JMP_PIN_BITS) >> PIO_SM0_EXECCTRL_JMP_PIN_LSB,
                                (config->pinhi >> PINHI_EXECCTRL_LSB) & 31u, p->gpiobase);
                if (r < 0)
                        rc = PICO_ERROR_BAD_ALIGNMENT;
                else
                        execctrl = (execctrl & ~PIO_SM0_EXECCTRL_JMP_PIN_BITS) | ((uint32_t)r << PIO_SM0_EXECCTRL_JMP_PIN_LSB);
        }
        if (rc == PICO_OK) {
                s->execctrl = execctrl & ~PIO_SM0_EXECCTRL_EXEC_STALLED_BITS;
                s->pinctrl = pinctrl;
        } else {
                sim_log("pio", "pio_sm_set_config(pio%u, sm%u): pins not reachable with GPIO base %u",
                        p->idx, sm, p->gpiobase);
        }
        sm_decode(s);
        leave(p);
        return rc;
}

/* ---------------------------------------------------------------- program memory */
static int find_offset_for_program(pio_t *p, const pio_program_t *program)
{
        uint32_t program_mask = mask_n(program->length);
        if (program->origin >= 0) {
                if ((uint8_t)program->origin > 32 - program->length)
                        return PICO_ERROR_GENERIC;
                return (p->used_mask & (program_mask << program->origin)) ? -1 : program->origin;
        }
        for (int i = 32 - program->length; i >= 0; i--)
                if (!(p->used_mask & (program_mask << (unsigned)i)))
                        return i;
        return PICO_ERROR_INSUFFICIENT_RESOURCES;
}

static bool is_gpio_compatible(const pio_t *p, uint32_t used_gpio_ranges)
{
        bool base = p->gpiobase != 0;
        return !((base && (used_gpio_ranges & 1)) || (!base && (used_gpio_ranges & 4)));
}

static int add_program_at_offset_check(const pio_t *p, const pio_program_t *program, uint offset)
{
        if (offset >= 32 || offset + program->length > 32 || program->length > 32)
                return PICO_ERROR_INVALID_ARG;
        if (program->pio_version > 1)
                return PICO_ERROR_VERSION_MISMATCH;
        if (!is_gpio_compatible(p, program->used_gpio_ranges))
                return PICO_ERROR_BAD_ALIGNMENT;
        if (program->origin >= 0 && (uint)program->origin != offset)
                return PICO_ERROR_BAD_ALIGNMENT;
        uint32_t program_mask = mask_n(program->length);
        return (p->used_mask & (program_mask << offset)) ? PICO_ERROR_INSUFFICIENT_RESOURCES : PICO_OK;
}

static int add_program_at_offset(pio_t *p, const pio_program_t *program, uint offset)
{
        int rc = add_program_at_offset_check(p, program, offset);
        if (rc != 0)
                return rc;
        for (uint i = 0; i < program->length; ++i) {
                uint16_t instr = program->instructions[i];
                /* WAIT GPIO holds the low 5 bits of the GPIO number: with GPIO base 16 flip bit 4 (SDK does this) */
                if ((instr & 0xe000u) == 0x2000u && !((instr >> 5) & 3u))
                        instr ^= (uint16_t)p->gpiobase;
                p->imem[offset + i] = (instr & 0xe000u) != 0 ? instr : (uint16_t)(instr + offset);
        }
        p->used_mask |= mask_n(program->length) << offset;
        return (int)offset;
}

bool pio_can_add_program(PIO pio, const pio_program_t *program)
{
        enter();
        pio_t *p = blk(pio);
        int rc = find_offset_for_program(p, program);
        if (rc >= 0)
                rc = add_program_at_offset_check(p, program, (uint)rc);
        leave(NULL);
        return rc == 0;
}

bool pio_can_add_program_at_offset(PIO pio, const pio_program_t *program, uint offset)
{
        enter();
        bool ok = add_program_at_offset_check(blk(pio), program, offset) == 0;
        leave(NULL);
        return ok;
}

int pio_add_program(PIO pio, const pio_program_t *program)
{
        enter();
        pio_t *p = blk(pio);
        int offset = find_offset_for_program(p, program);
        if (offset >= 0)
                offset = add_program_at_offset(p, program, (uint)offset);
        leave(p);
        return offset;
}

int pio_add_program_at_offset(PIO pio, const pio_program_t *program, uint offset)
{
        enter();
        pio_t *p = blk(pio);
        int rc = add_program_at_offset(p, program, offset);
        leave(p);
        return rc;
}

void pio_remove_program(PIO pio, const pio_program_t *program, uint loaded_offset)
{
        enter();
        pio_t *p = blk(pio);
        uint32_t m = mask_n(program->length) << loaded_offset;
        if ((p->used_mask & m) != m)
                sim_log("pio", "pio_remove_program: pio%u offset %u not fully loaded", p->idx, loaded_offset);
        p->used_mask &= ~m;
        leave(p);
}

void pio_clear_instruction_memory(PIO pio)
{
        enter();
        pio_t *p = blk(pio);
        p->used_mask = 0;
        for (unsigned i = 0; i < 32; i++)
                p->imem[i] = (uint16_t)pio_encode_jmp(i);
        leave(p);
}

/* ---------------------------------------------------------------- SM control */
static void sm_enable(sm_t *s, bool en)
{
        if (en && !s->enabled)
                s->tick = ticks_at(s, g_sys);   /* the divider kept running while disabled */
        s->enabled = en;
}

static void sm_clkdiv_restart(sm_t *s)
{
        s->div_base = g_sys;
        s->tick_base = s->tick;
}

static void sm_force_exec(pio_t *p, sm_t *s, uint instr)
{
        s->exec_instr = (uint16_t)instr;
        s->exec_pending = true;
        s->delay = 0;
        g_in_run++;
        exec_one(p, s);
        g_in_run--;
}

void pio_sm_set_enabled(PIO pio, uint sm, bool enabled)
{
        enter();
        sm_enable(smp(pio, sm), enabled);
        leave(blk(pio));
}

void pio_set_sm_mask_enabled(PIO pio, uint32_t mask, bool enabled)
{
        enter();
        pio_t *p = blk(pio);
        for (unsigned j = 0; j < NSM; j++)
                if (mask & (1u << j))
                        sm_enable(&p->sm[j], enabled);
        leave(p);
}

void pio_set_sm_multi_mask_enabled(PIO pio, uint32_t mask_prev, uint32_t mask, uint32_t mask_next, bool enabled)
{
        enter();
        unsigned i = PIO_NUM(pio);
        pio_t *pp = &g_pio[(i + NPIO - 1) % NPIO], *p = blk(pio), *pn = &g_pio[(i + 1) % NPIO];
        for (unsigned j = 0; j < NSM; j++) {
                if (mask_prev & (1u << j)) sm_enable(&pp->sm[j], enabled);
                if (mask & (1u << j))      sm_enable(&p->sm[j], enabled);
                if (mask_next & (1u << j)) sm_enable(&pn->sm[j], enabled);
        }
        mirror(pp);
        mirror(pn);
        leave(p);
}

void pio_sm_restart(PIO pio, uint sm)
{
        enter();
        sm_restart(smp(pio, sm));
        leave(blk(pio));
}

void pio_restart_sm_mask(PIO pio, uint32_t mask)
{
        enter();
        pio_t *p = blk(pio);
        for (unsigned j = 0; j < NSM; j++)
                if (mask & (1u << j))
                        sm_restart(&p->sm[j]);
        leave(p);
}

void pio_sm_clkdiv_restart(PIO pio, uint sm)
{
        enter();
        sm_clkdiv_restart(smp(pio, sm));
        leave(blk(pio));
}

void pio_clkdiv_restart_sm_mask(PIO pio, uint32_t mask)
{
        enter();
        pio_t *p = blk(pio);
        for (unsigned j = 0; j < NSM; j++)
                if (mask & (1u << j))
                        sm_clkdiv_restart(&p->sm[j]);
        leave(p);
}

void pio_clkdiv_restart_sm_multi_mask(PIO pio, uint32_t mask_prev, uint32_t mask, uint32_t mask_next)
{
        enter();
        unsigned i = PIO_NUM(pio);
        pio_t *pp = &g_pio[(i + NPIO - 1) % NPIO], *p = blk(pio), *pn = &g_pio[(i + 1) % NPIO];
        for (unsigned j = 0; j < NSM; j++) {
                if (mask_prev & (1u << j)) sm_clkdiv_restart(&pp->sm[j]);
                if (mask & (1u << j))      sm_clkdiv_restart(&p->sm[j]);
                if (mask_next & (1u << j)) sm_clkdiv_restart(&pn->sm[j]);
        }
        leave(p);
}

void pio_enable_sm_mask_in_sync(PIO pio, uint32_t mask)
{
        enter();
        pio_t *p = blk(pio);
        for (unsigned j = 0; j < NSM; j++)
                if (mask & (1u << j)) {
                        sm_clkdiv_restart(&p->sm[j]);
                        sm_enable(&p->sm[j], true);
                }
        leave(p);
}

void pio_enable_sm_multi_mask_in_sync(PIO pio, uint32_t mask_prev, uint32_t mask, uint32_t mask_next)
{
        enter();
        unsigned i = PIO_NUM(pio);
        pio_t *pp = &g_pio[(i + NPIO - 1) % NPIO], *p = blk(pio), *pn = &g_pio[(i + 1) % NPIO];
        for (unsigned j = 0; j < NSM; j++) {
                if (mask_prev & (1u << j)) { sm_clkdiv_restart(&pp->sm[j]); sm_enable(&pp->sm[j], true); }
                if (mask & (1u << j))      { sm_clkdiv_restart(&p->sm[j]);  sm_enable(&p->sm[j], true); }
                if (mask_next & (1u << j)) { sm_clkdiv_restart(&pn->sm[j]); sm_enable(&pn->sm[j], true); }
        }
        mirror(pp);
        mirror(pn);
        leave(p);
}

int pio_sm_init(PIO pio, uint sm, uint initial_pc, const pio_sm_config *config)
{
        if (initial_pc >= 32)
                sim_panic("pio_sm_init: initial_pc %u", initial_pc);
        pio_sm_set_enabled(pio, sm, false);
        int rc;
        if (config) {
                rc = pio_sm_set_config(pio, sm, config);
        } else {
                pio_sm_config c = pio_get_default_sm_config();
                rc = pio_sm_set_config(pio, sm, &c);
        }
        if (rc)
                return rc;
        enter();
        pio_t *p = blk(pio);
        sm_t *s = smp(pio, sm);
        fifos_clear(s);
        p->fdebug &= ~(((1u << PIO_FDEBUG_TXOVER_LSB) | (1u << PIO_FDEBUG_RXUNDER_LSB) |
                        (1u << PIO_FDEBUG_TXSTALL_LSB) | (1u << PIO_FDEBUG_RXSTALL_LSB)) << sm);
        sm_restart(s);
        sm_clkdiv_restart(s);
        sm_force_exec(p, s, pio_encode_jmp(initial_pc));
        leave(p);
        return PICO_OK;
}

/* ---------------------------------------------------------------- IRQs */
static void irq_src(PIO pio, uint irq_index, uint32_t mask, bool enabled)
{
        enter();
        pio_t *p = blk(pio);
        if (irq_index > 1)
                sim_panic("PIO irq index %u", irq_index);
        if (enabled)
                p->inte[irq_index] |= mask;
        else
                p->inte[irq_index] &= ~mask;
        /* flags already set raise the line now */
        if ((p->irq_flags << 8) & p->inte[irq_index])
                sim_irq_raise(PIO0_IRQ_0 + 2u * p->idx + irq_index);
        leave(p);
}

void pio_set_irq0_source_enabled(PIO pio, pio_interrupt_source_t source, bool enabled)
{
        irq_src(pio, 0, 1u << source, enabled);
}
void pio_set_irq1_source_enabled(PIO pio, pio_interrupt_source_t source, bool enabled)
{
        irq_src(pio, 1, 1u << source, enabled);
}
void pio_set_irq0_source_mask_enabled(PIO pio, uint32_t source_mask, bool enabled)
{
        irq_src(pio, 0, source_mask, enabled);
}
void pio_set_irq1_source_mask_enabled(PIO pio, uint32_t source_mask, bool enabled)
{
        irq_src(pio, 1, source_mask, enabled);
}
void pio_set_irqn_source_enabled(PIO pio, uint irq_index, pio_interrupt_source_t source, bool enabled)
{
        irq_src(pio, irq_index, 1u << source, enabled);
}
void pio_set_irqn_source_mask_enabled(PIO pio, uint irq_index, uint32_t source_mask, bool enabled)
{
        irq_src(pio, irq_index, source_mask, enabled);
}

bool pio_interrupt_get(PIO pio, uint pio_interrupt_num)
{
        enter();
        bool v = (blk(pio)->irq_flags >> (pio_interrupt_num & 7u)) & 1u;
        leave(NULL);
        return v;
}

void pio_interrupt_clear(PIO pio, uint pio_interrupt_num)
{
        enter();
        pio_t *p = blk(pio);
        p->irq_flags &= ~(1u << (pio_interrupt_num & 7u));
        leave(p);
}

/* ---------------------------------------------------------------- exec / pc / pins config */
uint8_t pio_sm_get_pc(PIO pio, uint sm)
{
        enter();
        uint8_t pc = smp(pio, sm)->pc;
        leave(NULL);
        return pc;
}

void pio_sm_exec(PIO pio, uint sm, uint instr)
{
        enter();
        sm_force_exec(blk(pio), smp(pio, sm), instr);
        leave(blk(pio));
}

bool pio_sm_is_exec_stalled(PIO pio, uint sm)
{
        enter();
        bool v = smp(pio, sm)->exec_pending;
        leave(NULL);
        return v;
}

void pio_sm_exec_wait_blocking(PIO pio, uint sm, uint instr)
{
        pio_sm_exec(pio, sm, instr);
        while (pio_sm_is_exec_stalled(pio, sm))
                tight_loop_contents();
}

void pio_sm_set_wrap(PIO pio, uint sm, uint wrap_target, uint wrap)
{
        enter();
        sm_t *s = smp(pio, sm);
        s->execctrl = (s->execctrl & ~(PIO_SM0_EXECCTRL_WRAP_TOP_BITS | PIO_SM0_EXECCTRL_WRAP_BOTTOM_BITS)) |
                      ((wrap_target & 31u) << PIO_SM0_EXECCTRL_WRAP_BOTTOM_LSB) | ((wrap & 31u) << PIO_SM0_EXECCTRL_WRAP_TOP_LSB);
        sm_decode(s);
        leave(blk(pio));
}

static uint rel_or_panic(const pio_t *p, uint pin)
{
        if (pin < p->gpiobase || pin - p->gpiobase > 31)
                sim_panic("PIO%u: GPIO %u not reachable with GPIO base %u", p->idx, pin, p->gpiobase);
        return pin - p->gpiobase;
}

void pio_sm_set_out_pins(PIO pio, uint sm, uint out_base, uint out_count)
{
        enter();
        pio_t *p = blk(pio);
        sm_t *s = smp(pio, sm);
        uint r = rel_or_panic(p, out_base);
        s->pinctrl = (s->pinctrl & ~(PIO_SM0_PINCTRL_OUT_BASE_BITS | PIO_SM0_PINCTRL_OUT_COUNT_BITS)) |
                     (r << PIO_SM0_PINCTRL_OUT_BASE_LSB) | ((out_count & 63u) << PIO_SM0_PINCTRL_OUT_COUNT_LSB);
        sm_decode(s);
        leave(p);
}

void pio_sm_set_set_pins(PIO pio, uint sm, uint set_base, uint set_count)
{
        enter();
        pio_t *p = blk(pio);
        sm_t *s = smp(pio, sm);
        uint r = rel_or_panic(p, set_base);
        s->pinctrl = (s->pinctrl & ~(PIO_SM0_PINCTRL_SET_BASE_BITS | PIO_SM0_PINCTRL_SET_COUNT_BITS)) |
                     (r << PIO_SM0_PINCTRL_SET_BASE_LSB) | ((set_count & 7u) << PIO_SM0_PINCTRL_SET_COUNT_LSB);
        sm_decode(s);
        leave(p);
}

void pio_sm_set_in_pins(PIO pio, uint sm, uint in_base)
{
        enter();
        pio_t *p = blk(pio);
        sm_t *s = smp(pio, sm);
        uint r = rel_or_panic(p, in_base);
        s->pinctrl = (s->pinctrl & ~PIO_SM0_PINCTRL_IN_BASE_BITS) | (r << PIO_SM0_PINCTRL_IN_BASE_LSB);
        sm_decode(s);
        leave(p);
}

void pio_sm_set_sideset_pins(PIO pio, uint sm, uint sideset_base)
{
        enter();
        pio_t *p = blk(pio);
        sm_t *s = smp(pio, sm);
        uint r = rel_or_panic(p, sideset_base);
        s->pinctrl = (s->pinctrl & ~PIO_SM0_PINCTRL_SIDESET_BASE_BITS) | (r << PIO_SM0_PINCTRL_SIDESET_BASE_LSB);
        sm_decode(s);
        leave(p);
}

void pio_sm_set_jmp_pin(PIO pio, uint sm, uint pin)
{
        enter();
        pio_t *p = blk(pio);
        sm_t *s = smp(pio, sm);
        uint r = rel_or_panic(p, pin);
        s->execctrl = (s->execctrl & ~PIO_SM0_EXECCTRL_JMP_PIN_BITS) | (r << PIO_SM0_EXECCTRL_JMP_PIN_LSB);
        sm_decode(s);
        leave(p);
}

void pio_sm_set_clkdiv_int_frac8(PIO pio, uint sm, uint32_t div_int, uint8_t div_frac8)
{
        enter();
        sm_t *s = smp(pio, sm);
        if ((div_int >> 16) || (div_int == 0 && div_frac8))
                sim_panic("pio_sm_set_clkdiv_int_frac8: bad divider %u.%u", div_int, div_frac8);
        s->clkdiv = ((uint32_t)div_frac8 << PIO_SM0_CLKDIV_FRAC_LSB) | (div_int << PIO_SM0_CLKDIV_INT_LSB);
        sm_decode(s);
        leave(blk(pio));
}

/* ---------------------------------------------------------------- FIFOs */
void pio_sm_put(PIO pio, uint sm, uint32_t data)
{
        enter();
        pio_t *p = blk(pio);
        sm_t *s = smp(pio, sm);
        if (!tx_push(s, data))
                p->fdebug |= 1u << (PIO_FDEBUG_TXOVER_LSB + sm);
        leave(p);
}

uint32_t pio_sm_get(PIO pio, uint sm)
{
        enter();
        pio_t *p = blk(pio);
        sm_t *s = smp(pio, sm);
        uint32_t w = 0;
        if (s->rx_count)
                w = rx_pop(s);
        else
                p->fdebug |= 1u << (PIO_FDEBUG_RXUNDER_LSB + sm);
        leave(p);
        return w;
}

bool pio_sm_is_rx_fifo_full(PIO pio, uint sm)
{
        enter();
        bool v = rx_full(smp(pio, sm));
        leave(NULL);
        return v;
}
bool pio_sm_is_rx_fifo_empty(PIO pio, uint sm)
{
        enter();
        bool v = smp(pio, sm)->rx_count == 0;
        leave(NULL);
        return v;
}
uint pio_sm_get_rx_fifo_level(PIO pio, uint sm)
{
        enter();
        uint v = smp(pio, sm)->rx_count;
        leave(NULL);
        return v;
}
bool pio_sm_is_tx_fifo_full(PIO pio, uint sm)
{
        enter();
        sm_t *s = smp(pio, sm);
        bool v = s->tx_count >= s->tx_depth;
        leave(NULL);
        return v;
}
bool pio_sm_is_tx_fifo_empty(PIO pio, uint sm)
{
        enter();
        bool v = smp(pio, sm)->tx_count == 0;
        leave(NULL);
        return v;
}
uint pio_sm_get_tx_fifo_level(PIO pio, uint sm)
{
        enter();
        uint v = smp(pio, sm)->tx_count;
        leave(NULL);
        return v;
}

void pio_sm_put_blocking(PIO pio, uint sm, uint32_t data)
{
        for (;;) {
                enter();
                sm_t *s = smp(pio, sm);
                if (tx_push(s, data)) {
                        leave(blk(pio));
                        return;
                }
                leave(NULL);
                tight_loop_contents();
        }
}

uint32_t pio_sm_get_blocking(PIO pio, uint sm)
{
        for (;;) {
                enter();
                sm_t *s = smp(pio, sm);
                if (s->rx_count) {
                        uint32_t w = rx_pop(s);
                        leave(blk(pio));
                        return w;
                }
                leave(NULL);
                tight_loop_contents();
        }
}

void pio_sm_drain_tx_fifo(PIO pio, uint sm)
{
        enter();
        pio_t *p = blk(pio);
        sm_t *s = smp(pio, sm);
        uint instr = s->autopull ? pio_encode_out(pio_null, 32) : pio_encode_pull(false, false);
        unsigned guard = 0;
        while (s->tx_count && guard++ < 64)
                sm_force_exec(p, s, instr);
        leave(p);
}

void pio_sm_clear_fifos(PIO pio, uint sm)
{
        enter();
        fifos_clear(smp(pio, sm));
        leave(blk(pio));
}

/* ---------------------------------------------------------------- pin values / directions */
static void set_pins_masked(pio_t *p, uint32_t values, uint32_t mask)
{
        p->out = (p->out & ~mask) | (values & mask);
        publish(p);
}
static void set_dirs_masked(pio_t *p, uint32_t dirs, uint32_t mask)
{
        p->oe = (p->oe & ~mask) | (dirs & mask);
        publish(p);
}

void pio_sm_set_pins(PIO pio, uint sm, uint32_t pin_values)
{
        enter();
        pio_t *p = blk(pio);
        (void)smp(pio, sm);
        set_pins_masked(p, pin_values >> p->gpiobase, 0xffffffffu);
        leave(p);
}
void pio_sm_set_pins64(PIO pio, uint sm, uint64_t pin_values)
{
        enter();
        pio_t *p = blk(pio);
        (void)smp(pio, sm);
        set_pins_masked(p, (uint32_t)(pin_values >> p->gpiobase), 0xffffffffu);
        leave(p);
}
void pio_sm_set_pins_with_mask(PIO pio, uint sm, uint32_t pin_values, uint32_t pin_mask)
{
        enter();
        pio_t *p = blk(pio);
        (void)smp(pio, sm);
        set_pins_masked(p, pin_values >> p->gpiobase, pin_mask >> p->gpiobase);
        leave(p);
}
void pio_sm_set_pins_with_mask64(PIO pio, uint sm, uint64_t pin_values, uint64_t pin_mask)
{
        enter();
        pio_t *p = blk(pio);
        (void)smp(pio, sm);
        set_pins_masked(p, (uint32_t)(pin_values >> p->gpiobase), (uint32_t)(pin_mask >> p->gpiobase));
        leave(p);
}
void pio_sm_set_pindirs_with_mask(PIO pio, uint sm, uint32_t pin_dirs, uint32_t pin_mask)
{
        enter();
        pio_t *p = blk(pio);
        (void)smp(pio, sm);
        set_dirs_masked(p, pin_dirs >> p->gpiobase, pin_mask >> p->gpiobase);
        leave(p);
}
void pio_sm_set_pindirs_with_mask64(PIO pio, uint sm, uint64_t pin_dirs, uint64_t pin_mask)
{
        enter();
        pio_t *p = blk(pio);
        (void)smp(pio, sm);
        set_dirs_masked(p, (uint32_t)(pin_dirs >> p->gpiobase), (uint32_t)(pin_mask >> p->gpiobase));
        leave(p);
}

int pio_sm_set_consecutive_pindirs(PIO pio, uint sm, uint pin, uint count, bool is_out)
{
        enter();
        pio_t *p = blk(pio);
        (void)smp(pio, sm);
        int rc = PICO_OK;
        if (pin < p->gpiobase || pin - p->gpiobase >= 32u) {
                rc = PICO_ERROR_INVALID_ARG;
        } else {
                uint32_t m = rotl32(mask_n(count), pin - p->gpiobase);
                set_dirs_masked(p, is_out ? m : 0, m);
        }
        leave(p);
        return rc;
}

void pio_set_input_sync_bypass_with_mask(PIO pio, uint32_t bypass_enables, uint32_t pin_mask)
{
        enter();
        pio_t *p = blk(pio);
        uint32_t m = pin_mask >> p->gpiobase;
        p->input_sync_bypass = (p->input_sync_bypass & ~m) | ((bypass_enables >> p->gpiobase) & m);
        leave(p);
}
void pio_set_input_sync_bypass_with_mask64(PIO pio, uint64_t bypass_enables, uint64_t pin_mask)
{
        enter();
        pio_t *p = blk(pio);
        uint32_t m = (uint32_t)(pin_mask >> p->gpiobase);
        p->input_sync_bypass = (p->input_sync_bypass & ~m) | ((uint32_t)(bypass_enables >> p->gpiobase) & m);
        leave(p);
}

/* ---------------------------------------------------------------- claims */
void pio_sm_claim(PIO pio, uint sm)
{
        enter();
        pio_t *p = blk(pio);
        (void)smp(pio, sm);
        if (p->claimed & (1u << sm)) {
                sim_unlock();
                panic("PIO %u SM %u already claimed", p->idx, sm);
        }
        p->claimed |= (uint8_t)(1u << sm);
        leave(NULL);
}

void pio_claim_sm_mask(PIO pio, uint sm_mask)
{
        for (uint i = 0; sm_mask; i++, sm_mask >>= 1u)
                if (sm_mask & 1u)
                        pio_sm_claim(pio, i);
}

void pio_sm_unclaim(PIO pio, uint sm)
{
        enter();
        blk(pio)->claimed &= (uint8_t)~(1u << sm);
        leave(NULL);
}

int pio_claim_unused_sm(PIO pio, bool required)
{
        enter();
        pio_t *p = blk(pio);
        int r = PICO_ERROR_GENERIC;
        for (unsigned j = 0; j < NSM; j++)
                if (!(p->claimed & (1u << j))) {
                        p->claimed |= (uint8_t)(1u << j);
                        r = (int)j;
                        break;
                }
        leave(NULL);
        if (r < 0 && required)
                panic("No PIO state machines are available");
        return r;
}

bool pio_sm_is_claimed(PIO pio, uint sm)
{
        enter();
        bool v = (blk(pio)->claimed >> sm) & 1u;
        leave(NULL);
        return v;
}

bool pio_claim_free_sm_and_add_program(const pio_program_t *program, PIO *pio_out, uint *sm_out, uint *offset_out)
{
        int pio_num = NPIO;
        while (pio_num--) {
                PIO pio = PIO_INSTANCE((uint)pio_num);
                int sm_or_error = pio_claim_unused_sm(pio, false);
                if (sm_or_error >= 0) {
                        int offset_or_error = pio_add_program(pio, program);
                        if (offset_or_error >= 0) {
                                *pio_out = pio;
                                *sm_out = (uint)sm_or_error;
                                *offset_out = (uint)offset_or_error;
                                return true;
                        }
                        pio_sm_unclaim(pio, (uint)sm_or_error);
                }
        }
        return false;
}

/* Same algorithm as SDK 2.3.0 pio.c: pass 0 looks for a PIO whose current GPIO base already reaches the range
 * (highest-numbered PIO first); pass 1 (set_gpio_base) claims all four SMs of a PIO so its base can be changed. */
bool pio_claim_free_sm_and_add_program_for_gpio_range(const pio_program_t *program, PIO *pio_out, uint *sm_out,
                                                      uint *offset_out, uint gpio_start, uint gpio_count,
                                                      bool set_gpio_base)
{
        if (gpio_start + gpio_count > MAX(32u, NUM_BANK0_GPIOS) || !gpio_count)
                return false;
        uint32_t required_gpio_ranges = (1u << (gpio_start >> 4)) | (1u << ((gpio_start + gpio_count - 1) >> 4));
        int passes = set_gpio_base ? 2 : 1;
        for (int pass = 0; pass < passes; pass++) {
                int pio_num = NPIO;
                while (pio_num--) {
                        PIO pio = PIO_INSTANCE((uint)pio_num);
                        int8_t sm_index[NSM];
                        int num_claimed;
                        for (num_claimed = 0; num_claimed < (pass ? (int)NSM : 1); num_claimed++) {
                                sm_index[num_claimed] = (int8_t)pio_claim_unused_sm(pio, false);
                                if (sm_index[num_claimed] < 0)
                                        break;
                        }
                        int rc = num_claimed - (pass ? (int)NSM : 1);
                        if (rc >= 0) {
                                enter();
                                pio_t *p = blk(pio);
                                if (pass)
                                        set_gpio_base_unsafe(p, (required_gpio_ranges & 4) ? 16 : 0);
                                rc = is_gpio_compatible(p, required_gpio_ranges) ? 0 : -1;
                                if (rc >= 0)
                                        rc = find_offset_for_program(p, program);
                                if (rc >= 0)
                                        rc = add_program_at_offset(p, program, (uint)rc);
                                if (rc >= 0) {
                                        *pio_out = pio;
                                        *sm_out = (uint)sm_index[0];
                                        *offset_out = (uint)rc;
                                }
                                leave(p);
                        }
                        for (int i = (rc >= 0); i < num_claimed; i++)
                                pio_sm_unclaim(pio, (uint)sm_index[i]);
                        if (rc >= 0)
                                return true;
                }
        }
        return false;
}

void pio_remove_program_and_unclaim_sm(const pio_program_t *program, PIO pio, uint sm, uint offset)
{
        pio_remove_program(pio, program, offset);
        pio_sm_unclaim(pio, sm);
}
