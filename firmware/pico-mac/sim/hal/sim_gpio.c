/* GPIO pads of the virtual RP2350B: function select, SIO registers, pulls, device drive, watchers, edge IRQs.
 * A pad's level = MCU drive (if its selected peripheral output-enables it) else device drive else external pull
 * (netlist) else pad pull else 0. See sim.h. */
#include <stdio.h>
#include <string.h>

#include "sim.h"
#include "sim_internal.h"
#include "sim_piodma.h"

#include "pico.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/structs/sio.h"

#define MAX_WATCH 8

struct pad {
        uint8_t funcsel;
        int8_t  pad_pull;       /* +1 up, -1 down */
        bool    ie;
        bool    sio_out, sio_oe;
        int8_t  peri_val[SIM_PERI_COUNT];
        int8_t  peri_oe[SIM_PERI_COUNT];
        int8_t  dev_drive;      /* -1 released */
        int8_t  level;
        bool    floating_logged;
        bool    contention_logged;
        sim_pin_cb watch_cb[MAX_WATCH];
        void   *watch_ctx[MAX_WATCH];
        uint8_t nwatch;
        uint32_t irq_mask[2];   /* enabled events per core */
        uint32_t irq_events;    /* pending events */
};

static struct pad pads[SIM_NUM_GPIO];
sio_hw_t sim_sio_regs;
static uint32_t shadow_out_lo, shadow_out_hi, shadow_oe_lo, shadow_oe_hi;
static gpio_irq_callback_t gpio_cb[2];

static enum sim_peri peri_of_func(uint8_t f, int gpio)
{
        (void)gpio;
        switch (f) {
        case GPIO_FUNC_SIO: return SIM_PERI_SIO;
        case GPIO_FUNC_PIO0: return SIM_PERI_PIO0;
        case GPIO_FUNC_PIO1: return SIM_PERI_PIO1;
        case GPIO_FUNC_PIO2: return SIM_PERI_PIO2;
        case GPIO_FUNC_PWM: return SIM_PERI_PWM;
        case GPIO_FUNC_I2C: return SIM_PERI_I2C;
        case GPIO_FUNC_UART: case GPIO_FUNC_UART_AUX: return SIM_PERI_UART;
        case GPIO_FUNC_SPI: return SIM_PERI_SPI;
        case GPIO_FUNC_XIP_CS1: return SIM_PERI_XIP_CS1;    /* = GPCK on other pins; only GPIO0 is used */
        default: return SIM_PERI_COUNT;
        }
}

enum sim_peri sim_gpio_function_peri(int gpio)
{
        if (gpio < 0 || gpio >= SIM_NUM_GPIO)
                return SIM_PERI_COUNT;
        return peri_of_func(pads[gpio].funcsel, gpio);
}

/* MCU drive of a pad: 0/1, or -1 when the selected peripheral does not drive it. */
static int mcu_drive(int g)
{
        struct pad *p = &pads[g];
        enum sim_peri per = peri_of_func(p->funcsel, g);
        switch (per) {
        case SIM_PERI_SIO:
                return p->sio_oe ? p->sio_out : -1;
        case SIM_PERI_COUNT:
                return -1;
        case SIM_PERI_I2C:
                /* open drain: the controller only pulls low; the sim models I2C at transfer level */
                return -1;
        case SIM_PERI_UART:
                return 1;       /* TX idles high; RX pins are not driven (the line is pulled by the far end) */
        case SIM_PERI_XIP_CS1:
                return 1;       /* CS1 idles high between transfers */
        default:
                return p->peri_oe[per] ? p->peri_val[per] : -1;
        }
}

static void raise_gpio_irq(int g, int old, int lvl)
{
        struct pad *p = &pads[g];
        uint32_t ev = lvl ? GPIO_IRQ_EDGE_RISE : GPIO_IRQ_EDGE_FALL;
        (void)old;
        if ((p->irq_mask[0] | p->irq_mask[1]) & ev) {
                p->irq_events |= ev;
                sim_irq_raise(IO_IRQ_BANK0);
        }
}

static void update_pad(int g)
{
        struct pad *p = &pads[g];
        int m = mcu_drive(g);
        int lvl;
        if (m >= 0) {
                lvl = m;
                if (p->dev_drive >= 0 && p->dev_drive != m && !p->contention_logged) {
                        p->contention_logged = true;
                        sim_fail("gpio", "GPIO%d: MCU drives %d while a device drives %d (contention)", g, m, p->dev_drive);
                }
        } else if (p->dev_drive >= 0) {
                lvl = p->dev_drive;
        } else {
                int ohms = 0;
                int ext = sim_wiring_pull(g, &ohms);
                if (ext)
                        lvl = ext > 0;
                else if (p->pad_pull)
                        lvl = p->pad_pull > 0;
                else {
                        lvl = p->level;        /* floating: keeps its last value (bus hold), reported once */
                        if (!p->floating_logged && p->ie && p->funcsel == GPIO_FUNC_SIO && !p->sio_oe) {
                                p->floating_logged = true;
                                sim_log("gpio", "GPIO%d is a floating input (no driver, no pull)", g);
                        }
                }
        }
        if (lvl != p->level) {
                int old = p->level;
                p->level = (int8_t)lvl;
                uint64_t t;
                if (!sim_pio_event_time_ns(&t))
                        t = sim_now_ns();
                for (unsigned i = 0; i < p->nwatch; i++)
                        p->watch_cb[i](p->watch_ctx[i], g, lvl, t);
                raise_gpio_irq(g, old, lvl);
        }
}

void sim_gpio_init(void)
{
        sim_lock();
        for (int g = 0; g < SIM_NUM_GPIO; g++) {
                memset(&pads[g], 0, sizeof(pads[g]));
                pads[g].funcsel = GPIO_FUNC_NULL;
                pads[g].pad_pull = -1;          /* RP2350 reset state: pull-down enabled */
                pads[g].dev_drive = -1;
                pads[g].ie = true;
                pads[g].level = 0;
        }
        for (int g = 0; g < SIM_NUM_GPIO; g++)
                update_pad(g);
        sim_unlock();
}

int sim_gpio_pad_pull(int gpio) { return pads[gpio].pad_pull; }

void sim_gpio_set_peri_out(int gpio, enum sim_peri peri, int value, int oe)
{
        if (gpio < 0 || gpio >= SIM_NUM_GPIO || peri >= SIM_PERI_COUNT)
                return;
        struct pad *p = &pads[gpio];
        if (p->peri_val[peri] == (value ? 1 : 0) && p->peri_oe[peri] == (oe ? 1 : 0))
                return;
        sim_lock();
        p->peri_val[peri] = value ? 1 : 0;
        p->peri_oe[peri] = oe ? 1 : 0;
        if (peri_of_func(p->funcsel, gpio) == peri)
                update_pad(gpio);
        sim_unlock();
}

int sim_pin_level(int gpio)
{
        if (gpio < 0 || gpio >= SIM_NUM_GPIO)
                return 0;
        return pads[gpio].level;
}

void sim_pin_drive(int gpio, int level)
{
        if (gpio < 0 || gpio >= SIM_NUM_GPIO)
                return;
        sim_lock();
        pads[gpio].dev_drive = (int8_t)(level < 0 ? -1 : !!level);
        update_pad(gpio);
        sim_unlock();
}

void sim_pin_watch(int gpio, sim_pin_cb cb, void *ctx)
{
        if (gpio < 0 || gpio >= SIM_NUM_GPIO)
                return;
        sim_lock();
        struct pad *p = &pads[gpio];
        if (p->nwatch < MAX_WATCH) {
                p->watch_cb[p->nwatch] = cb;
                p->watch_ctx[p->nwatch] = ctx;
                p->nwatch++;
        }
        sim_unlock();
}

/* ---------------------------------------------------------------- SIO register block */
static void sio_apply_out(uint64_t new_out)
{
        for (int g = 0; g < SIM_NUM_GPIO; g++) {
                bool v = (new_out >> g) & 1u;
                if (pads[g].sio_out != v) {
                        pads[g].sio_out = v;
                        update_pad(g);
                }
        }
}

static void sio_apply_oe(uint64_t new_oe)
{
        for (int g = 0; g < SIM_NUM_GPIO; g++) {
                bool v = (new_oe >> g) & 1u;
                if (pads[g].sio_oe != v) {
                        pads[g].sio_oe = v;
                        update_pad(g);
                }
        }
}

static uint64_t cur_out(void)
{
        uint64_t v = 0;
        for (int g = 0; g < SIM_NUM_GPIO; g++)
                v |= (uint64_t)pads[g].sio_out << g;
        return v;
}

static uint64_t cur_oe(void)
{
        uint64_t v = 0;
        for (int g = 0; g < SIM_NUM_GPIO; g++)
                v |= (uint64_t)pads[g].sio_oe << g;
        return v;
}

/* Called with the lock held, from every register access. The write-only set/clr/togl registers read back 0 on
 * the real chip; here a non-zero value is a pending write. gpio_out / gpio_oe are compared with the value the
 * simulator last put there. */
void sim_gpio_sync_regs(void)
{
        sio_hw_t *r = &sim_sio_regs;
        uint64_t out = cur_out(), oe = cur_oe();
        uint64_t o = out, e = oe;
        uint32_t v;

        if (r->gpio_out != shadow_out_lo) o = (o & ~0xffffffffull) | r->gpio_out;
        if (r->gpio_hi_out != shadow_out_hi) o = (o & 0xffffffffull) | ((uint64_t)(r->gpio_hi_out & 0xffffu) << 32);
        if (r->gpio_oe != shadow_oe_lo) e = (e & ~0xffffffffull) | r->gpio_oe;
        if (r->gpio_hi_oe != shadow_oe_hi) e = (e & 0xffffffffull) | ((uint64_t)(r->gpio_hi_oe & 0xffffu) << 32);
        if ((v = __atomic_exchange_n(&r->gpio_clr, 0u, __ATOMIC_SEQ_CST))) o &= ~(uint64_t)v;
        if ((v = __atomic_exchange_n(&r->gpio_hi_clr, 0u, __ATOMIC_SEQ_CST))) o &= ~((uint64_t)(v & 0xffffu) << 32);
        if ((v = __atomic_exchange_n(&r->gpio_set, 0u, __ATOMIC_SEQ_CST))) o |= v;
        if ((v = __atomic_exchange_n(&r->gpio_hi_set, 0u, __ATOMIC_SEQ_CST))) o |= (uint64_t)(v & 0xffffu) << 32;
        if ((v = __atomic_exchange_n(&r->gpio_togl, 0u, __ATOMIC_SEQ_CST))) o ^= v;
        if ((v = __atomic_exchange_n(&r->gpio_hi_togl, 0u, __ATOMIC_SEQ_CST))) o ^= (uint64_t)(v & 0xffffu) << 32;
        if ((v = __atomic_exchange_n(&r->gpio_oe_clr, 0u, __ATOMIC_SEQ_CST))) e &= ~(uint64_t)v;
        if ((v = __atomic_exchange_n(&r->gpio_hi_oe_clr, 0u, __ATOMIC_SEQ_CST))) e &= ~((uint64_t)(v & 0xffffu) << 32);
        if ((v = __atomic_exchange_n(&r->gpio_oe_set, 0u, __ATOMIC_SEQ_CST))) e |= v;
        if ((v = __atomic_exchange_n(&r->gpio_hi_oe_set, 0u, __ATOMIC_SEQ_CST))) e |= (uint64_t)(v & 0xffffu) << 32;
        if ((v = __atomic_exchange_n(&r->gpio_oe_togl, 0u, __ATOMIC_SEQ_CST))) e ^= v;
        if ((v = __atomic_exchange_n(&r->gpio_hi_oe_togl, 0u, __ATOMIC_SEQ_CST))) e ^= (uint64_t)(v & 0xffffu) << 32;
        if (o != out)
                sio_apply_out(o);
        if (e != oe)
                sio_apply_oe(e);

        uint64_t in = 0;
        for (int g = 0; g < SIM_NUM_GPIO; g++)
                if (pads[g].ie && pads[g].level)
                        in |= 1ull << g;
        *(volatile uint32_t *)&r->gpio_in = (uint32_t)in;
        *(volatile uint32_t *)&r->gpio_hi_in = (uint32_t)(in >> 32);
        *(volatile uint32_t *)&r->cpuid = (uint32_t)(sim_core_num() > 0 ? sim_core_num() : 0);
        shadow_out_lo = r->gpio_out = (uint32_t)o;
        shadow_out_hi = r->gpio_hi_out = (uint32_t)(o >> 32);
        shadow_oe_lo = r->gpio_oe = (uint32_t)e;
        shadow_oe_hi = r->gpio_hi_oe = (uint32_t)(e >> 32);
}

void sim_gpio_flush_pending(void)
{
        sim_lock();
        sim_gpio_sync_regs();
        sim_unlock();
}

/* ---------------------------------------------------------------- SDK API */
static void check_gpio(uint g, const char *fn)
{
        if (g >= SIM_NUM_GPIO)
                sim_panic("%s: GPIO%u out of range", fn, g);
}

void gpio_set_function(uint g, gpio_function_t fn)
{
        check_gpio(g, "gpio_set_function");
        sim_lock();
        if (pads[g].funcsel != (uint8_t)fn) {
                pads[g].funcsel = (uint8_t)fn;
                pads[g].ie = true;
                update_pad((int)g);
        }
        sim_unlock();
}

gpio_function_t gpio_get_function(uint g) { check_gpio(g, "gpio_get_function"); return (gpio_function_t)pads[g].funcsel; }

void gpio_init(uint g)
{
        check_gpio(g, "gpio_init");
        sim_hw_access();
        sim_lock();
        pads[g].sio_oe = false;
        pads[g].sio_out = false;
        sim_unlock();
        gpio_set_function(g, GPIO_FUNC_SIO);
}

void gpio_deinit(uint g) { gpio_set_function(g, GPIO_FUNC_NULL); }

void gpio_set_dir(uint g, bool out)
{
        check_gpio(g, "gpio_set_dir");
        sim_hw_access();
        sim_lock();
        pads[g].sio_oe = out;
        update_pad((int)g);
        sim_unlock();
}

bool gpio_get_dir(uint g) { return pads[g].sio_oe; }

void gpio_put(uint g, bool value)
{
        check_gpio(g, "gpio_put");
        sim_hw_access();
        sim_lock();
        pads[g].sio_out = value;
        update_pad((int)g);
        sim_unlock();
}

bool gpio_get(uint g)
{
        check_gpio(g, "gpio_get");
        sim_hw_access();
        return pads[g].ie ? pads[g].level != 0 : false;
}

bool gpio_get_out_level(uint g) { return pads[g].sio_out; }

void gpio_set_pulls(uint g, bool up, bool down)
{
        check_gpio(g, "gpio_set_pulls");
        sim_lock();
        pads[g].pad_pull = up ? 1 : (down ? -1 : 0);
        update_pad((int)g);
        sim_unlock();
}
void gpio_pull_up(uint g) { gpio_set_pulls(g, true, false); }
void gpio_pull_down(uint g) { gpio_set_pulls(g, false, true); }
void gpio_disable_pulls(uint g) { gpio_set_pulls(g, false, false); }
bool gpio_is_pulled_up(uint g) { return pads[g].pad_pull > 0; }
bool gpio_is_pulled_down(uint g) { return pads[g].pad_pull < 0; }
void gpio_set_input_enabled(uint g, bool en) { check_gpio(g, "gpio_set_input_enabled"); pads[g].ie = en; }
void gpio_set_drive_strength(uint g, enum gpio_drive_strength d) { (void)g; (void)d; }
void gpio_set_slew_rate(uint g, enum gpio_slew_rate s) { (void)g; (void)s; }

void gpio_put_masked64(uint64_t mask, uint64_t value)
{
        sim_hw_access();
        sim_lock();
        uint64_t o = cur_out();
        sio_apply_out((o & ~mask) | (value & mask));
        sim_unlock();
}
void gpio_put_masked(uint32_t mask, uint32_t value) { gpio_put_masked64(mask, value); }
void gpio_put_all(uint32_t value) { gpio_put_masked64(0xffffffffu, value); }
void gpio_set_mask64(uint64_t mask) { sim_hw_access(); sim_lock(); sio_apply_out(cur_out() | mask); sim_unlock(); }
void gpio_clr_mask64(uint64_t mask) { sim_hw_access(); sim_lock(); sio_apply_out(cur_out() & ~mask); sim_unlock(); }
void gpio_set_mask(uint32_t mask) { gpio_set_mask64(mask); }
void gpio_clr_mask(uint32_t mask) { gpio_clr_mask64(mask); }
void gpio_set_dir_masked(uint32_t mask, uint32_t value) { sim_hw_access(); sim_lock(); sio_apply_oe((cur_oe() & ~(uint64_t)mask) | (value & mask)); sim_unlock(); }
void gpio_set_dir_out_masked(uint32_t mask) { gpio_set_dir_masked(mask, mask); }
void gpio_set_dir_in_masked(uint32_t mask) { gpio_set_dir_masked(mask, 0); }
void gpio_set_dir_out_masked64(uint64_t mask) { sim_hw_access(); sim_lock(); sio_apply_oe(cur_oe() | mask); sim_unlock(); }
uint32_t gpio_get_all(void) { sim_hw_access(); return sim_sio_regs.gpio_in; }
uint64_t gpio_get_all64(void) { sim_hw_access(); return sim_sio_regs.gpio_in | ((uint64_t)sim_sio_regs.gpio_hi_in << 32); }
void gpio_init_mask(uint32_t mask) { for (uint g = 0; g < 32; g++) if (mask & (1u << g)) gpio_init(g); }

/* edge interrupts (IO_IRQ_BANK0) */
static void gpio_irq_dispatch(void)
{
        int c = sim_core_num();
        if (c < 0 || c > 1)
                return;
        for (int g = 0; g < SIM_NUM_GPIO; g++) {
                sim_lock();
                uint32_t ev = pads[g].irq_events & pads[g].irq_mask[c];
                pads[g].irq_events &= ~ev;
                sim_unlock();
                if (ev && gpio_cb[c])
                        gpio_cb[c]((uint)g, ev);
        }
}

void gpio_set_irq_enabled(uint g, uint32_t events, bool enabled)
{
        int c = sim_core_num() < 0 ? 0 : sim_core_num();
        sim_lock();
        if (enabled)
                pads[g].irq_mask[c] |= events;
        else
                pads[g].irq_mask[c] &= ~events;
        sim_unlock();
}

void gpio_set_irq_callback(gpio_irq_callback_t cb)
{
        int c = sim_core_num() < 0 ? 0 : sim_core_num();
        gpio_cb[c] = cb;
}

void gpio_set_irq_enabled_with_callback(uint g, uint32_t events, bool enabled, gpio_irq_callback_t cb)
{
        gpio_set_irq_enabled(g, events, enabled);
        gpio_set_irq_callback(cb);
        if (enabled) {
                irq_set_exclusive_handler(IO_IRQ_BANK0, gpio_irq_dispatch);
                irq_set_enabled(IO_IRQ_BANK0, true);
        }
}

void gpio_acknowledge_irq(uint g, uint32_t events) { sim_lock(); pads[g].irq_events &= ~events; sim_unlock(); }
