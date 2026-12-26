/* mock.h: as much of the Pico SDK as video_ls060.c, grey_panel.inc and panel.c use, on the clock and the panel of panelsim.c */
#ifndef MOCK_H
#define MOCK_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
typedef unsigned uint;
typedef uint64_t absolute_time_t;
#define __not_in_flash_func(f) f
#define count_of(a) (sizeof(a) / sizeof *(a))
#define tight_loop_contents() sim_us(1)
#define __dmb()
#define VINTAGE_NOTEBOOK_RP2350B 1
#define PICO_DEFAULT_UART_RX_PIN 13
enum { GPIO_IN, GPIO_OUT };
typedef enum { GPIO_FUNC_SIO, GPIO_FUNC_NULL, GPIO_FUNC_PIO } gpio_function_t;
enum { GPIO_IRQ_EDGE_RISE = 8, IO_IRQ_BANK0 = 21, clk_sys = 0, DMA_SIZE_32 = 2, PIO_FIFO_JOIN_TX = 1, PIO_FDEBUG_TXSTALL_LSB = 24, GPIO_DRIVE_STRENGTH_2MA = 0, GPIO_SLEW_RATE_SLOW = 0 };
void sim_us(uint32_t us); void sim_ns(uint32_t ns); void sim_flush(void);
typedef struct { uint32_t gpio_set, gpio_clr; } sio_t; extern sio_t sim_sio;
#define sio_hw (&sim_sio)
typedef struct { struct { uint32_t inte[8]; } proc0_irq_ctrl; } iob_t; extern iob_t sim_iob;
#define io_bank0_hw (&sim_iob)
typedef struct { volatile uint32_t fdebug, txf[4]; } pio_t; typedef pio_t *PIO; extern pio_t sim_pio;
#define pio0 (&sim_pio)
#define PIO_FUNCSEL_NUM(p, n) GPIO_FUNC_PIO
typedef struct { float div; } pio_sm_config; typedef struct { int x; } dma_channel_config;
uint32_t time_us_32(void); static inline uint64_t get_absolute_time(void) { return time_us_32(); } static inline int64_t absolute_time_diff_us(uint64_t a, uint64_t b) { return b - a; }
static inline void busy_wait_ms(uint32_t ms) { sim_us(ms * 1000); } static inline void busy_wait_at_least_cycles(uint32_t c) { sim_ns(c * 10 / 3); }
static inline uint32_t clock_get_hz(int c) { return 300000000; }
bool gpio_get(uint p); void gpio_put_masked64(uint64_t m, uint64_t v); void gpio_put(uint p, bool v);
#define NIL(n) static inline void n(uint a, uint b) { }
NIL(gpio_set_function) NIL(gpio_set_dir) NIL(gpio_set_drive_strength) NIL(gpio_set_slew_rate) NIL(gpio_acknowledge_irq) NIL(irq_set_enabled) NIL(gpio_set_input_enabled)
static inline void gpio_init(uint p) { } static inline void gpio_pull_up(uint p) { } static inline void gpio_disable_pulls(uint p) { }
void gpio_set_irq_enabled(uint p, uint32_t e, bool on); void gpio_add_raw_irq_handler(uint p, void (*f)(void)); uint32_t gpio_get_irq_event_mask(uint p);
static inline void gpio_set_irq_enabled_with_callback(uint p, uint32_t e, bool on, void *f) { }
extern const int lcd_ls060_write_program;
static inline bool pio_claim_free_sm_and_add_program_for_gpio_range(const int *p, PIO *o, uint *sm, uint *off, uint b, uint n, bool h) { *o = pio0; *sm = *off = 0; return true; }
static inline void pio_gpio_init(PIO p, uint g) { } static inline pio_sm_config lcd_ls060_write_program_get_default_config(uint o) { pio_sm_config c = { 1 }; return c; }
static inline void sm_config_set_out_pins(pio_sm_config *c, uint a, uint b) { } static inline void sm_config_set_set_pins(pio_sm_config *c, uint a, uint b) { }
static inline void sm_config_set_sideset_pins(pio_sm_config *c, uint a) { } static inline void sm_config_set_out_shift(pio_sm_config *c, bool a, bool b, uint n) { }
static inline void sm_config_set_fifo_join(pio_sm_config *c, int j) { } static inline void sm_config_set_clkdiv(pio_sm_config *c, float d) { c->div = d; }
void pio_sm_set_clkdiv(PIO p, uint sm, float d); static inline void pio_sm_init(PIO p, uint sm, uint o, const pio_sm_config *c) { pio_sm_set_clkdiv(p, sm, c->div); }
static inline void pio_sm_set_enabled(PIO p, uint sm, bool e) { } static inline bool pio_sm_is_tx_fifo_empty(PIO p, uint sm) { return true; }
static inline uint pio_get_dreq(PIO p, uint sm, bool t) { return 0; } static inline uint pio_get_index(PIO p) { return 0; } static inline uint pio_get_gpio_base(PIO p) { return 16; }
static inline int dma_claim_unused_channel(bool r) { return 0; } static inline dma_channel_config dma_channel_get_default_config(int c) { dma_channel_config d = { 0 }; return d; }
static inline void channel_config_set_transfer_data_size(dma_channel_config *c, int s) { } static inline void channel_config_set_read_increment(dma_channel_config *c, bool b) { }
static inline void channel_config_set_write_increment(dma_channel_config *c, bool b) { } static inline void channel_config_set_dreq(dma_channel_config *c, uint d) { }
static inline void dma_channel_configure(int ch, dma_channel_config *c, volatile void *w, const void *r, uint n, bool t) { }
void dma_channel_set_read_addr(int ch, const void *a, bool t); void dma_channel_set_trans_count(int ch, uint n, bool t); bool dma_channel_is_busy(int ch);
static inline void dma_channel_wait_for_finish_blocking(int ch) { while (dma_channel_is_busy(ch)) { } }
#endif
