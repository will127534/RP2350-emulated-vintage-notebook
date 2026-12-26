/* Stand-in for hardware/i2c.h. Transfers go to device models (sim_i2c_add_target) wired to the GPIOs that
 * carry this instance's SDA/SCL function. */
#ifndef _HARDWARE_I2C_H
#define _HARDWARE_I2C_H

#include "pico.h"
#include "pico/time.h"

typedef struct i2c_inst { int index; uint32_t baud; bool enabled; } i2c_inst_t;

#ifdef __cplusplus
extern "C" {
#endif
extern i2c_inst_t sim_i2c_inst[2];
uint i2c_init(i2c_inst_t *i2c, uint baudrate);
void i2c_deinit(i2c_inst_t *i2c);
uint i2c_set_baudrate(i2c_inst_t *i2c, uint baudrate);
static inline uint i2c_get_index(i2c_inst_t *i2c) { return (uint)i2c->index; }
int i2c_write_timeout_us(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len, bool nostop, uint timeout_us);
int i2c_read_timeout_us(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop, uint timeout_us);
int i2c_write_blocking(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len, bool nostop);
int i2c_read_blocking(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop);
int i2c_write_blocking_until(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len, bool nostop, absolute_time_t until);
int i2c_read_blocking_until(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop, absolute_time_t until);
#ifdef __cplusplus
}
#endif
#define i2c0 (&sim_i2c_inst[0])
#define i2c1 (&sim_i2c_inst[1])
#define i2c_default i2c0
#endif
