/* Simulator-internal functions shared between the HAL files (not for device models). */
#ifndef SIM_INTERNAL_H
#define SIM_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

/* sim_core.c */
void sim_time_init(void);
void sim_lock_init(void);
void sim_set_out_dir(const char *dir);
void sim_write_report(const char *status);
unsigned sim_fail_count(void);
void sim_set_thread_core(int core);

/* sim_main.c */
void sim_finish(const char *status);

/* sim_gpio.c */
void sim_gpio_init(void);
void sim_gpio_sync_regs(void);          /* apply pending SIO writes, refresh gpio_in / cpuid (lock held) */
void sim_gpio_flush_pending(void);      /* hw thread: apply SIO writes a core left pending */
int  sim_gpio_pad_pull(int gpio);       /* +1 up, -1 down, 0 none */

/* sim_periph.c */
void sim_periph_init(void);
void sim_periph_sync_regs(void);        /* QMI direct mode, POWMAN, QSPI pad status (lock held) */
bool sim_i2c_pins_for(int instance, int *sda, int *scl);

/* sim_wiring.c */
bool sim_wiring_load(const char *path);
int  sim_wiring_pull(int gpio, int *ohms);      /* +1 up, -1 down, 0 none */
int  sim_wiring_usbpath_gpio(void);             /* GPIO that selects the USB muxes, or -1 */
int  sim_wiring_gpio_by_net(const char *net);   /* GPIO on the net with that name, or -1 */
bool sim_wiring_usbpath_to_hub(int level);      /* does MCU D+ reach the hub upstream with that level? */

/* sim_tusb.c */
void sim_usb_init(void);
void sim_usb_inject_key(uint8_t modifier, const uint8_t keys[6]);
void sim_usb_inject_mouse(int dx, int dy, int buttons);

/* sim_main.c: console input queue (UART RX) */
void sim_uart_rx_push(const char *text);

#endif
