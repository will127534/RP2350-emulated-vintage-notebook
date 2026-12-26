/*
 * Notebook keyboard over I2C0 (the keyboard's STM32 as a slave at 0x42, QMK vnb keymap from 2026-12-21).
 */
#ifndef KBD_I2C_H
#define KBD_I2C_H

#include <stdint.h>

/* Core 0 main loop, once core 1 has finished setting up I2C0. Feeds the Mac's keys from the I2C report while no USB
 * keyboard is mounted, and passes the backlight level on the same way. */
void kbd_i2c_poll(void);

#endif
