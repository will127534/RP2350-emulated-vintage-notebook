/* umac VIA emulation
 *
 * Bare minimum support for ports A/B, shift register, and IRQs.
 * A couple of Mac-specific assumptions in here, as per comments...
 *
 * Copyright 2024 Matt Evans
 *
 * Permission is hereby granted, free of charge, to any person
 * obtaining a copy of this software and associated documentation files
 * (the "Software"), to deal in the Software without restriction,
 * including without limitation the rights to use, copy, modify, merge,
 * publish, distribute, sublicense, and/or sell copies of the Software,
 * and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
 * BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
 * ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>

#include "via.h"

#ifdef DEBUG
#define VDBG(...)       printf(__VA_ARGS__)
#else
#define VDBG(...)       do {} while(0)
#endif

#define VERR(...)       fprintf(stderr, __VA_ARGS__)

#define VIA_RB          0
#define VIA_RA          1
#define VIA_DDRB        2
#define VIA_DDRA        3
#define VIA_T1CL        4
#define VIA_T1CH        5
#define VIA_T1LL        6
#define VIA_T1LH        7
#define VIA_T2CL        8
#define VIA_T2CH        9
#define VIA_SR          10
#define VIA_ACR         11
#define VIA_PCR         12
#define VIA_IFR         13
#define  VIA_IRQ_CA     0x01
#define  VIA_IRQ_CB     0x02
#define  VIA_IRQ_SR     0x04
#define  VIA_IRQ_T2     0x20
#define  VIA_IRQ_T1     0x40
#define VIA_IER         14
#define VIA_RA_ALT      15 // No-handshake version

#define VIA_TIMER_CLOCK_HZ       783360u

static const char *dbg_regnames[] = {
        "VIA_RB",
        "VIA_RA",
        "VIA_DDRB",
        "VIA_DDRA",
        "VIA_T1CL",
        "VIA_T1CH",
        "VIA_T1LL",
        "VIA_T1LH",
        "VIA_T2CL",
        "VIA_T2CH",
        "VIA_SR",
        "VIA_ACR",
        "VIA_PCR",
        "VIA_IFR",
        "VIA_IER",
        "VIA_RA_ALT",
};

static uint8_t via_regs[16];
static struct via_cb via_callbacks;
static int irq_status = 0;
static uint8_t irq_active = 0;
static uint8_t irq_enable = 0;
static volatile uint32_t via_timer_write_count = 0;
static volatile uint32_t via_timer_read_count = 0;
static volatile uint32_t via_t1_service_count = 0;
static int via_warned_timers = 0;
static uint16_t via_t1_latch = 0xffffu;
static uint16_t via_t1_counter = 0xffffu;
static uint16_t via_t2_latch = 0xffffu;
static uint16_t via_t2_counter = 0xffffu;
static bool via_t1_running;
static bool via_t1_irq_fired;
static bool via_t2_running;
static bool via_t2_irq_fired;
static uint8_t via_t1_pb7_level = 1u;
static uint8_t via_last_regb_output = 0x80u;
static uint64_t via_last_tick_us;
static uint64_t via_tick_cycle_accum;
static volatile uint32_t via_pb7_edge_count;

static void via_assess_irq(void);

static void via_note_timer_access(const char *kind, unsigned int reg, uint8_t data)
{
        if (via_warned_timers)
                return;

        via_warned_timers = 1;
        VERR("WARNING: VIA timer access observed (%s %s = 0x%02x)\n",
             kind, dbg_regnames[reg], data);
}

void    via_init(struct via_cb *cb)
{
        for (int i = 0; i < 16; i++)
                via_regs[i] = 0;
        via_regs[VIA_RA] = 0x10; // Overlay, FIXME
        via_t1_latch = 0xffffu;
        via_t1_counter = 0xffffu;
        via_t2_latch = 0xffffu;
        via_t2_counter = 0xffffu;
        via_t1_running = false;
        via_t1_irq_fired = false;
        via_t2_running = false;
        via_t2_irq_fired = false;
        via_timer_write_count = 0;
        via_timer_read_count = 0;
        via_t1_service_count = 0;
        via_t1_pb7_level = 1u;
        via_last_regb_output = 0x80u;
        via_last_tick_us = 0;
        via_tick_cycle_accum = 0;
        via_pb7_edge_count = 0;
        if (cb)
                via_callbacks = *cb;
}

/* The 6522 also clears its ports on reset.  They are left alone here: the ROM writes them itself right after, and dropping
 * RA would put the ROM overlay back under the code that is executing the RESET instruction.
 */
void    via_reset(void)
{
        via_regs[VIA_ACR] = 0;
        via_regs[VIA_PCR] = 0;
        via_regs[VIA_IFR] = 0;
        via_regs[VIA_IER] = 0;
        via_t1_running = false;
        via_t1_irq_fired = false;
        via_t2_running = false;
        via_t2_irq_fired = false;
        irq_enable = 0;
        irq_active = 0;
        via_assess_irq();
}

static bool via_t1_free_run(void)
{
        return !!(via_regs[VIA_ACR] & 0x40u);
}

static bool via_t1_pb7_output_enabled(void)
{
        return !!((via_regs[VIA_ACR] & 0x80u) && (via_regs[VIA_DDRB] & 0x80u));
}

static bool via_t2_pulse_count_mode(void)
{
        return !!(via_regs[VIA_ACR] & 0x20u);
}

static uint8_t via_regb_output_value(void)
{
        uint8_t value = via_regs[VIA_RB];

        if (via_t1_pb7_output_enabled())
                value = (uint8_t)((value & 0x7fu) | (via_t1_pb7_level ? 0x80u : 0x00u));

        return value;
}

static void via_notify_regb_output(void)
{
        uint8_t value = via_regb_output_value();

        if (value != via_last_regb_output) {
                if ((value ^ via_last_regb_output) & 0x80u)
                        via_pb7_edge_count++;
                via_last_regb_output = value;
                if (via_callbacks.rb_change)
                        via_callbacks.rb_change(value);
        }
}

static void via_t1_clear_irq(void)
{
        irq_active &= (uint8_t)~VIA_IRQ_T1;
}

static void via_t2_clear_irq(void)
{
        irq_active &= (uint8_t)~VIA_IRQ_T2;
}

static void via_t1_reload_counter(void)
{
        via_t1_counter = via_t1_latch;
        via_t1_running = true;
        via_t1_irq_fired = false;
}

static void via_t2_reload_counter(void)
{
        via_t2_counter = via_t2_latch;
        via_t2_running = true;
        via_t2_irq_fired = false;
}

static void via_timer_step(uint32_t cycles)
{
        while (cycles) {
                uint32_t chunk = cycles;

                if (via_t1_running) {
                        bool event_pending = via_t1_free_run() || !via_t1_irq_fired;
                        uint32_t remaining = (uint32_t)via_t1_counter + 1u;

                        if (event_pending && chunk > remaining)
                                chunk = remaining;
                }

                if (via_t2_running && !via_t2_pulse_count_mode() && !via_t2_irq_fired) {
                        uint32_t remaining = (uint32_t)via_t2_counter + 1u;

                        if (chunk > remaining)
                                chunk = remaining;
                }

                if (via_t1_running) {
                        bool event_pending = via_t1_free_run() || !via_t1_irq_fired;

                        if (event_pending && chunk > (uint32_t)via_t1_counter) {
                                irq_active |= VIA_IRQ_T1;
                                if (via_t1_pb7_output_enabled()) {
                                        if (via_t1_free_run()) {
                                                via_t1_pb7_level ^= 1u;
                                        } else {
                                                via_t1_pb7_level = 1u;
                                        }
                                        via_notify_regb_output();
                                }
                                if (via_t1_free_run()) {
                                        via_t1_reload_counter();
                                } else {
                                        via_t1_irq_fired = true;
                                        via_t1_counter = 0xffffu;
                                }
                        } else {
                                via_t1_counter = (uint16_t)(via_t1_counter - chunk);
                        }
                }

                if (via_t2_running && !via_t2_pulse_count_mode()) {
                        if (!via_t2_irq_fired && chunk > (uint32_t)via_t2_counter) {
                                irq_active |= VIA_IRQ_T2;
                                via_t2_irq_fired = true;
                                via_t2_counter = 0xffffu;
                        } else {
                                via_t2_counter = (uint16_t)(via_t2_counter - chunk);
                        }
                }

                cycles -= chunk;
        }

        via_assess_irq();
}

static void via_update_rega(uint8_t data)
{
        if ((via_regs[VIA_RA] ^ data) && via_callbacks.ra_change)
                via_callbacks.ra_change(data);
}

static void via_update_regb(uint8_t data)
{
        (void)data;
}

static int sr_tx_pending = -1;

static void via_update_sr(uint8_t data)
{
        /* Mac assumption: SR active when ACR SR control selects
         * external clock:
         */
        if ((via_regs[VIA_ACR] & 0x1c) == 0x1c) {
                if (sr_tx_pending >= 0) {
                        /* Doh! */
                        VDBG("[VIA: SR send whilst send (%02x) active!]\n", sr_tx_pending);
                }
                /* When SR's written, the ROM'll wait for the IRQ
                 * indicating the byte's transmitted.  At that point,
                 * it'll expect a response (but not too soon).  So,
                 * flag that the TX occurred, and mark tbe byte
                 * pending to deal with in the runloop "a little bit
                 * later" -- the response seems to get lost if it's
                 * reflected back too soon.
                 */
                sr_tx_pending = data;
                irq_active |= VIA_IRQ_SR;
        } else if ((via_regs[VIA_ACR] & 0x1c) == 0x18) {
                /* Mac sends a byte of zeroes fuelled by phi2, as a
                 * method to pull KbdData low (to get the kbd's
                 * attention).  The d/s implies SRMC=110 completion
                 * should also trigger IRQ vector 2, but empirically
                 * this screws things up and code doesn't seem to
                 * expect it.  So don't trigger IRQ.
                 */
                VDBG("[VIA: SR send (val %02x)]\n", data);
                via_regs[VIA_SR] = 0;
        }
}

/* Called when the VIA_IRQ_SR interrupt is acknowledged, i.e. that the
 * Mac's aware of the last TX/RX.  We can then use it to pace out the
 * transmit callback action -- the response then cannot race with the
 * IRQ showing the TX has completed.
 */
static void via_sr_done(void)
{
        if (sr_tx_pending >= 0) {
                uint8_t data = (uint8_t)sr_tx_pending;
                sr_tx_pending = -1;
                if (via_callbacks.sr_tx)
                        via_callbacks.sr_tx(data);
        }
}

// 6 Timer 1
// 5 Timer 2
// 4 Keyboard clock
// 3 Keyboard data bit
// 2 Keyboard data ready
// 1 CA2: Vertical blanking interrupt
// 0 CA1: One-second interrupt

static void via_assess_irq(void)
{
        int irq = 0;
        static uint8_t last_active = 0;
        uint8_t active = irq_enable & irq_active & 0x7f;
        irq = active != 0;

        if (active != last_active) {
                VDBG("[VIA: IRQ state now %02x]\n", active);
                last_active = active;
        }
        if (irq != irq_status) {
                via_callbacks.irq_set(irq);
                irq_status = irq;
        }
}

/* A[12:9] select regs */
void    via_write(unsigned int address, uint8_t data)
{
        unsigned int r = (address >> 9) & 0xf;
        const char *rname = dbg_regnames[r];
        (void)rname; // Unused if !DEBUG
        VDBG("[VIA: WR %02x -> %s (0x%x)]\n", data, rname, r);

        int dowrite = 1;
	switch (r) {
        case VIA_RA:
        case VIA_RA_ALT:
                via_update_rega(data);
                r = VIA_RA;
                break;
        case VIA_RB:
                via_update_regb(data);
#ifdef UMAC_PB100
                irq_active &= (uint8_t)~0x18;   /* as a 6522 does: touching port B clears the CB1 and CB2 flags (the power
                                                 * manager's interrupt is CB1 and its handler clears it no other way) */
                via_assess_irq();
#endif
                break;
        case VIA_DDRA:
                break; // FIXME
        case VIA_DDRB:
                break; // FIXME
        case VIA_T1CL:
                via_timer_write_count++;
                via_t1_service_count++;
                via_note_timer_access("write", r, data);
                via_t1_latch = (via_t1_latch & 0xff00u) | data;
                via_regs[VIA_T1LL] = data;
                via_regs[VIA_T1CL] = data;
                break;
        case VIA_T1CH:
                via_timer_write_count++;
                via_t1_service_count++;
                via_note_timer_access("write", r, data);
                via_t1_latch = ((uint16_t)data << 8) | (via_t1_latch & 0x00ffu);
                via_regs[VIA_T1LH] = data;
                via_regs[VIA_T1CH] = data;
                via_t1_reload_counter();
                via_t1_clear_irq();
                if (via_t1_pb7_output_enabled()) {
                        via_t1_pb7_level = 0u;
                        via_notify_regb_output();
                }
                break;
        case VIA_T1LL:
                via_timer_write_count++;
                via_t1_service_count++;
                via_note_timer_access("write", r, data);
                via_t1_latch = (via_t1_latch & 0xff00u) | data;
                via_regs[VIA_T1LL] = data;
                via_regs[VIA_T1CL] = data;
                break;
        case VIA_T1LH:
                via_timer_write_count++;
                via_t1_service_count++;
                via_note_timer_access("write", r, data);
                via_t1_latch = ((uint16_t)data << 8) | (via_t1_latch & 0x00ffu);
                via_regs[VIA_T1LH] = data;
                via_regs[VIA_T1CH] = data;
                via_t1_clear_irq();
                break;
        case VIA_T2CL:
                via_timer_write_count++;
                via_note_timer_access("write", r, data);
                via_t2_latch = (via_t2_latch & 0xff00u) | data;
                via_regs[VIA_T2CL] = data;
                break;
        case VIA_T2CH:
                via_timer_write_count++;
                via_note_timer_access("write", r, data);
                via_t2_latch = ((uint16_t)data << 8) | (via_t2_latch & 0x00ffu);
                via_regs[VIA_T2CH] = data;
                via_t2_reload_counter();
                via_t2_clear_irq();
                break;
        case VIA_SR:
                via_update_sr(data);
                dowrite = 0;
                break;
        case VIA_IER:
                if (data & 0x80)
                        irq_enable |= data & 0x7f;
                else
                        irq_enable &= ~(data & 0x7f);
                break;
        case VIA_IFR: {
                int which_acked = (irq_active & data);
                irq_active &= ~data;
                /* If ISR is acking the SR IRQ, a TX or RX is complete,
                 * and we might want to then trigger other actions.
                 */
                if (which_acked & VIA_IRQ_SR)
                        via_sr_done();
        } break;
        case VIA_PCR:
                VDBG("VIA PCR %02x\n", data);
                break;
        default:
                VDBG("[VIA: unhandled WR %02x to %s (reg 0x%x)]\n", data, rname, r);
        }

        if (dowrite)
                via_regs[r] = data;
        if (r == VIA_RB || r == VIA_DDRB || r == VIA_ACR)
                via_notify_regb_output();
        via_assess_irq();
}

uint8_t via_read_ifr(void)
{
        uint8_t active = irq_enable & irq_active & 0x7f;
        return irq_active | (active ? 0x80 : 0);
}

static uint8_t via_read_rega(void)
{
        uint8_t data = (via_callbacks.ra_in) ? via_callbacks.ra_in() : 0;
        uint8_t ddr = via_regs[VIA_DDRA];
        // DDR=1 is output, so take ORA version:
        return (ddr & via_regs[VIA_RA]) | (~ddr & data);
}

static uint8_t via_read_regb(void)
{
        uint8_t data = (via_callbacks.rb_in) ? via_callbacks.rb_in() : 0;
        uint8_t ddr = via_regs[VIA_DDRB];
        uint8_t outputs = via_regb_output_value();
        return (ddr & outputs) | (~ddr & data);
}

uint8_t via_read(unsigned int address)
{
        unsigned int r = (address >> 9) & 0xf;
        const char *rname = dbg_regnames[r];
        uint8_t data = via_regs[r];
        (void)rname; // Unused if !DEBUG

        switch (r) {
        case VIA_RA:
        case VIA_RA_ALT:
                data = via_read_rega();
                break;

        case VIA_RB:
                data = via_read_regb();
#ifdef UMAC_PB100
                irq_active &= (uint8_t)~0x18;
                via_assess_irq();
#endif
                break;

        case VIA_SR:
                irq_active &= ~0x04;
                break;

        case VIA_IER:
                data = 0x80 | irq_enable;
                break;

        case VIA_IFR:
                data = via_read_ifr();
                break;
        case VIA_T1CL:
                via_timer_read_count++;
                via_note_timer_access("read", r, (uint8_t)via_t1_counter);
                data = (uint8_t)via_t1_counter;
                via_t1_clear_irq();
                break;
        case VIA_T1CH:
                via_timer_read_count++;
                via_note_timer_access("read", r, (uint8_t)(via_t1_counter >> 8));
                data = (uint8_t)(via_t1_counter >> 8);
                break;
        case VIA_T1LL:
                via_timer_read_count++;
                via_note_timer_access("read", r, (uint8_t)via_t1_latch);
                data = (uint8_t)via_t1_latch;
                break;
        case VIA_T1LH:
                via_timer_read_count++;
                via_note_timer_access("read", r, (uint8_t)(via_t1_latch >> 8));
                data = (uint8_t)(via_t1_latch >> 8);
                break;
        case VIA_T2CL:
                via_timer_read_count++;
                via_note_timer_access("read", r, (uint8_t)via_t2_counter);
                data = (uint8_t)via_t2_counter;
                via_t2_clear_irq();
                break;
        case VIA_T2CH:
                via_timer_read_count++;
                via_note_timer_access("read", r, (uint8_t)(via_t2_counter >> 8));
                data = (uint8_t)(via_t2_counter >> 8);
                break;
        default:
                VDBG("[VIA: unhandled RD of %s (reg 0x%x)]\n", rname, r);
        }
        VDBG("[VIA: RD %02x <- %s (0x%x)]\n", data, rname, r);
        via_assess_irq();
        return data;
}

/* Time param in us */
void    via_tick(uint64_t time)
{
        uint64_t elapsed_us;
        uint64_t total_cycles;
        uint32_t whole_cycles;

        if (!via_last_tick_us) {
                via_last_tick_us = time;
                return;
        }
        if (time <= via_last_tick_us)
                return;

        elapsed_us = time - via_last_tick_us;
        via_last_tick_us = time;

        total_cycles = via_tick_cycle_accum + (elapsed_us * VIA_TIMER_CLOCK_HZ);
        whole_cycles = (uint32_t)(total_cycles / 1000000u);
        via_tick_cycle_accum = total_cycles % 1000000u;

        if (whole_cycles)
                via_timer_step(whole_cycles);
}

/* External world pipes CA1/CA2 events (passage of time) in here:
 */
uint8_t via_get_ora(void)       /* the port A output latch, whatever the direction register says */
{
        return via_regs[VIA_RA];
}

/* Set interrupt flags by their 6522 bits: 0x01 CA2, 0x02 CA1, 0x08 CB2, 0x10 CB1 (the PowerBook 100 machine uses CB1) */
void    via_irq_raise(uint8_t ifr_bits)
{
        irq_active |= ifr_bits & 0x7f;
        via_assess_irq();
}

void    via_caX_event(int ca)
{
        if (ca == 1) {
                irq_active |= VIA_IRQ_CA;
        } else if (ca == 2) {
                irq_active |= VIA_IRQ_CB;
        }
        via_assess_irq();
}

void    via_sr_rx(uint8_t val)
{
        /* If SR config in ACR is external (yes! a Mac assumption!)
         * then fill SR with value and trigger SR IRQ:
         */
        VDBG("[VIAL sr_rx %02x (acr %02x)]\n", val, via_regs[VIA_ACR]);
        if ((via_regs[VIA_ACR] & 0x1c) == 0x0c) {
                via_regs[VIA_SR] = val;
                irq_active |= VIA_IRQ_SR;
                VDBG("[VIA sr_rx received, IRQ pending]\n");
                via_assess_irq();
        } else {
                VDBG("[VIA ACR SR state %02x, not receiving]\n", via_regs[VIA_ACR]);
        }
}

uint32_t via_debug_timer_write_count(void)
{
        return via_timer_write_count;
}

uint32_t via_debug_timer_read_count(void)
{
        return via_timer_read_count;
}

uint32_t via_debug_t1_service_count(void)
{
        return via_t1_service_count;
}

uint32_t via_next_event_us(uint32_t max_us)
{
        uint32_t min_cycles = 0xffffffffu;

        if (!max_us)
                return 0;

        if (via_t1_running) {
                if (via_t1_free_run() || !via_t1_irq_fired) {
                        uint32_t cycles = (uint32_t)via_t1_counter + 1u;
                        if (cycles < min_cycles)
                                min_cycles = cycles;
                }
        }

        if (via_t2_running && !via_t2_pulse_count_mode() && !via_t2_irq_fired) {
                uint32_t cycles = (uint32_t)via_t2_counter + 1u;
                if (cycles < min_cycles)
                        min_cycles = cycles;
        }

        if (min_cycles == 0xffffffffu)
                return max_us;

        {
                uint32_t us = (uint32_t)(((uint64_t)min_cycles * 1000000u +
                                          (VIA_TIMER_CLOCK_HZ - 1u)) / VIA_TIMER_CLOCK_HZ);
                if (!us)
                        us = 1u;
                return us < max_us ? us : max_us;
        }
}

void    via_get_sound_output_state(int *pb7_timer_output_enabled,
                                   int *pb7_square_wave,
                                   int *pb7_level,
                                   int *t1_running,
                                   uint16_t *t1_latch)
{
        if (pb7_timer_output_enabled)
                *pb7_timer_output_enabled = via_t1_pb7_output_enabled() ? 1 : 0;
        if (pb7_square_wave)
                *pb7_square_wave = via_t1_free_run() ? 1 : 0;
        if (pb7_level)
                *pb7_level = via_t1_pb7_level ? 1 : 0;
        if (t1_running)
                *t1_running = (via_t1_running && (via_t1_free_run() || !via_t1_irq_fired)) ? 1 : 0;
        if (t1_latch)
                *t1_latch = via_t1_latch;
}

void    via_get_debug_state(uint8_t *acr,
                            uint8_t *ddrb,
                            uint8_t *rb,
                            uint8_t *ier,
                            uint8_t *ifr)
{
        if (acr)
                *acr = via_regs[VIA_ACR];
        if (ddrb)
                *ddrb = via_regs[VIA_DDRB];
        if (rb)
                *rb = via_regs[VIA_RB];
        if (ier)
                *ier = irq_enable;
        if (ifr)
                *ifr = via_read_ifr();
}

void    via_get_pb7_activity(uint32_t *edge_count, int *level)
{
        if (edge_count)
                *edge_count = via_pb7_edge_count;
        if (level)
                *level = (via_regb_output_value() & 0x80u) ? 1 : 0;
}
