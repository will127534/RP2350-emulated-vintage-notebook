/*
 * Virtual notebook board: shared simulator interface.
 *
 * The real firmware sources (../../src) are compiled for the PC against the stand-in Pico SDK headers in
 * ../include. Those headers call into the simulator through this interface. Device models (LCD panel, codec,
 * PSRAM, USB path) connect to RP2350 GPIOs only through the board wiring that tools/gen_wiring.py derives
 * from the KiCad netlists, so a pin that is wrong in the schematic or in hw.h shows up as a device that never
 * sees its signal.
 *
 * Threads:
 *   core 0  = the process main thread (firmware main())
 *   core 1  = a thread started by multicore_launch_core1()
 *   hw      = the hardware thread: advances PIO state machines, DMA and device tickers in real time
 * All pin/device state is protected by one recursive lock (sim_lock / sim_unlock). Device callbacks are
 * always called with the lock held and must not block.
 */
#ifndef SIM_H
#define SIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- time */
uint64_t sim_now_ns(void);                      /* monotonic, 0 at simulator start */
static inline uint64_t sim_now_us(void) { return sim_now_ns() / 1000u; }
void     sim_sleep_ns(uint64_t ns);             /* real sleep; services IRQs of the calling core */

/* ---------------------------------------------------------------- lock */
void sim_lock(void);                            /* recursive */
void sim_unlock(void);

/* ---------------------------------------------------------------- logging / output */
void        sim_log(const char *component, const char *fmt, ...);  /* to <out>/sim.log, one line per call */
const char *sim_out_dir(void);                  /* output directory (exists) */
void        sim_fail(const char *component, const char *fmt, ...); /* record a check failure (report.json) */
void        sim_note(const char *component, const char *key, const char *fmt, ...); /* record a result value */

/* ---------------------------------------------------------------- cores and IRQs */
int  sim_core_num(void);                        /* 0, 1, or -1 on the hw thread / device threads */
/* Raise an interrupt line (RP2350 IRQ number, e.g. DMA_IRQ_1, IO_IRQ_BANK0). It is delivered to every core
 * that has it enabled, at that core's next simulator call (HAL function or register access), unless the core
 * has interrupts disabled. Safe to call from any thread, with or without the lock. */
void sim_irq_raise(unsigned irq);

/* ---------------------------------------------------------------- GPIO pins (MCU side) */
#define SIM_NUM_GPIO 48

/* Peripheral output slots. The pad drives the output of the peripheral its FUNCSEL selects. */
enum sim_peri {
        SIM_PERI_SIO = 0,
        SIM_PERI_PIO0, SIM_PERI_PIO1, SIM_PERI_PIO2,
        SIM_PERI_PWM, SIM_PERI_I2C, SIM_PERI_UART, SIM_PERI_SPI, SIM_PERI_XIP_CS1,
        SIM_PERI_COUNT
};

/* Set the output value / output enable a peripheral presents to a pad (PIO calls this for its pins). The pad
 * only drives the pin if its function select picks that peripheral. Watchers fire on a change of the pin's
 * resolved level. Call with or without the lock. */
void sim_gpio_set_peri_out(int gpio, enum sim_peri peri, int value, int oe);
/* Which peripheral the pad's FUNCSEL currently selects (SIM_PERI_COUNT if none / NULL function). */
enum sim_peri sim_gpio_function_peri(int gpio);

/* Resolved level of a GPIO net: MCU drive if output-enabled, else device drive, else pull (external pulls from
 * the netlist, then the pad's own pull-up / pull-down), else 0 (floating reads 0 and is logged once). */
int  sim_pin_level(int gpio);

/* Device side: drive a GPIO net from a device (0 or 1), or release it (-1). A device driving against an
 * MCU output on the same net is recorded as a contention failure. */
void sim_pin_drive(int gpio, int level);

/* Watch the resolved level of a GPIO. cb(ctx, gpio, level, t_ns) is called with the lock held on every change,
 * from whichever thread caused it (a core writing SIO, or the hw thread running PIO). */
typedef void (*sim_pin_cb)(void *ctx, int gpio, int level, uint64_t t_ns);
void sim_pin_watch(int gpio, sim_pin_cb cb, void *ctx);

/* ---------------------------------------------------------------- board wiring (from the KiCad netlists) */
/* Wiring entries come from out/wiring.txt (written by tools/gen_wiring.py). A device model asks for its own pin
 * by the function name the device's datasheet gives that pin (e.g. "panel", "WR"; "codec", "BCLK").
 *   >= 0             : the RP2350 GPIO number whose net reaches that device pin (through series resistors <= 100 R)
 *   SIM_WIRE_LOW     : the pin is tied to GND (directly or through a resistor)
 *   SIM_WIRE_HIGH    : the pin is tied to a supply
 *   SIM_WIRE_OTHER   : connected to something that is not an RP2350 GPIO (another device, a QSPI pad, ...)
 *   SIM_WIRE_NC      : not connected / not found
 */
#define SIM_WIRE_LOW   (-2)
#define SIM_WIRE_HIGH  (-3)
#define SIM_WIRE_OTHER (-4)
#define SIM_WIRE_NC    (-5)
int         sim_wire(const char *device, const char *pin_function);
const char *sim_wire_net(const char *device, const char *pin_function);   /* net name on the device side, or "" */

/* ---------------------------------------------------------------- hardware thread tickers */
/* fn(ctx, now_ns) is called from the hw thread with the lock held, roughly every 20 us (not exact; use now_ns).
 * Used for device timing (panel ACK / OVSYNC, codec sample clock checks). */
typedef void (*sim_tick_fn)(void *ctx, uint64_t now_ns);
void sim_add_ticker(sim_tick_fn fn, void *ctx);

/* ---------------------------------------------------------------- PIO and DMA (sim_pio.c, sim_dma.c) */
/* Advance every enabled PIO state machine to now_ns (hw thread only). PIO time follows clk_sys and each SM's
 * clock divider; the emulator drives pins through sim_gpio_set_peri_out(). */
void     sim_pio_run_until(uint64_t now_ns);
/* TX FIFO access for the DMA model (DREQ). Returns false if the FIFO is full. */
bool     sim_pio_txf_push(unsigned pio_index, unsigned sm, uint32_t word);
unsigned sim_pio_txf_level(unsigned pio_index, unsigned sm);
unsigned sim_pio_txf_depth(unsigned pio_index, unsigned sm);      /* 4, or 8 when joined TX */
/* Is this address the TXF register of some PIO SM? (DMA write target). */
bool     sim_pio_txf_addr(const volatile void *addr, unsigned *pio_index, unsigned *sm);
/* Move data for every active DMA channel whose DREQ allows it (hw thread only). Raises DMA IRQs on completion. */
void     sim_dma_service(uint64_t now_ns);

/* ---------------------------------------------------------------- clocks */
uint32_t sim_clk_sys_hz(void);
/* Frequency (Hz) and duty (0..1) of a PWM output currently routed to this GPIO, or 0 if none. */
double   sim_pwm_freq_on_gpio(int gpio, double *duty);

/* ---------------------------------------------------------------- I2C */
/* A device model registers as an I2C target on the bus whose SDA/SCL pins it is wired to. The I2C HAL
 * delivers a transfer to it only if the firmware's I2C instance has SDA and SCL function-selected on the
 * GPIOs that the device's SDA / SCL are wired to, so a wrong bus pin fails here. */
typedef struct sim_i2c_target {
        uint8_t addr;                           /* 7-bit */
        int     sda_gpio, scl_gpio;
        /* Write: bytes from the controller. Return number of bytes ACKed (len = all). stop = STOP after. */
        int   (*write)(void *ctx, const uint8_t *buf, size_t len, bool stop);
        /* Read: fill buf. Return number of bytes supplied. */
        int   (*read)(void *ctx, uint8_t *buf, size_t len, bool stop);
        void   *ctx;
        const char *name;
} sim_i2c_target_t;
void sim_i2c_add_target(const sim_i2c_target_t *t);

/* ---------------------------------------------------------------- device models */
/* Each model has an init function called once at start (after wiring is loaded, before firmware main()) and an
 * optional finish function called at the end of the run (write files, final checks). */
void panel_ls060_init(void);
void panel_ls060_finish(void);
void codec_aic3100_init(void);
void codec_aic3100_finish(void);

#ifdef __cplusplus
}
#endif
#endif
