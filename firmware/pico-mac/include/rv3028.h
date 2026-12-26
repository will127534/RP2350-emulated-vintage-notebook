/*
 * RV-3028-C7 real-time clock (notebook mainboard U52, I2C0 address 0x52).
 */
#ifndef RV3028_H
#define RV3028_H

#include <stdbool.h>
#include <stdint.h>

struct rv3028_time {
        uint8_t sec, min, hour, weekday, day, month;
        uint16_t year;
};

/* Checks / sets the configuration EEPROM (backup switchover LSM, trickle charger off) and reads the time.
 * Returns false if the chip does not answer. Call with I2C0 initialised, from one core only. */
bool rv3028_init(struct rv3028_time *now);

/* Sets the time (year 2000..2099). False if the chip does not take it. Same rule: I2C0 from one core. */
bool rv3028_set_time(const struct rv3028_time *t);

/* The chip had lost power (its power-on flag was set) when rv3028_init() ran: the time it gave is not a real one. */
extern volatile uint32_t rv3028_lost_power;

/* Seconds since 1904-01-01, the Mac's clock, to and from a date. */
uint32_t rv3028_to_mac_seconds(const struct rv3028_time *t);
void rv3028_from_mac_seconds(uint32_t mac_seconds, struct rv3028_time *t);

#endif
