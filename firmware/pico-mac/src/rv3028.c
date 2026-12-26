/*
 * RV-3028-C7 RTC set-up for the notebook mainboard (U52 on I2C0, INT on GPIO31 PWR_INT_N).
 *
 * Source: Micro Crystal RV-3028-C7 Application Manual: slave address 1010010b (5.6); Status 0Eh (EEbusy D7,
 * PORF D0); Control 1 0Fh (EERD D3); EE Command 27h (write 00h, then 11h = UPDATE all configuration RAM to
 * EEPROM, 3.11); EEPROM Backup 37h (EEOffset[0] D7, BSIE D6, TCE D5, FEDE D4, BSM D3:D2, TCR D1:D0, 3.15.6);
 * BSM 11 = Level Switching Mode, BSM 00 = switchover disabled (default on delivery, 4.x).
 * The board needs TCE = 0 (CR1220 primary cell behind D6) and BSM = LSM (fab README).
 */
#include <stdio.h>
#include "hardware/i2c.h"
#include "pico/time.h"
#include "rv3028.h"

#define RV_ADDR         0x52u
#define RV_I2C          i2c0
#define RV_TIMEOUT_US   2000u
#define REG_SECONDS     0x00u
#define REG_STATUS      0x0eu
#define REG_CONTROL1    0x0fu
#define REG_EECMD       0x27u
#define REG_EEBACKUP    0x37u
#define ST_EEBUSY       0x80u
#define ST_PORF         0x01u
#define C1_EERD         0x08u
#define EEB_TCE         0x20u
#define EEB_BSM_MASK    0x0cu
#define EEB_BSM_LSM     0x0cu

static bool rv_read(uint8_t reg, uint8_t *buf, size_t n)
{
        if (i2c_write_timeout_us(RV_I2C, RV_ADDR, &reg, 1, true, RV_TIMEOUT_US) != 1)
                return false;
        return i2c_read_timeout_us(RV_I2C, RV_ADDR, buf, n, false, RV_TIMEOUT_US) == (int)n;
}

static bool rv_write(uint8_t reg, uint8_t val)
{
        uint8_t b[2] = { reg, val };
        return i2c_write_timeout_us(RV_I2C, RV_ADDR, b, 2, false, RV_TIMEOUT_US) == 2;
}

static bool rv_wait_eeprom(void)
{
        uint8_t st;
        for (int i = 0; i < 100; i++) {                 /* EEPROM write: up to tens of ms */
                if (!rv_read(REG_STATUS, &st, 1))
                        return false;
                if (!(st & ST_EEBUSY))
                        return true;
                sleep_ms(1);
        }
        return false;
}

static uint8_t bcd(uint8_t v) { return (uint8_t)((v >> 4) * 10u + (v & 0x0fu)); }
static uint8_t to_bcd(unsigned int v) { return (uint8_t)(((v / 10u) << 4) | (v % 10u)); }

volatile uint32_t rv3028_lost_power;

/* Days since 1970-01-01 for a date, and back (H. Hinnant's civil-date arithmetic). */
static int32_t days_from_civil(int32_t y, unsigned int m, unsigned int d)
{
        y -= m <= 2;
        int32_t era = (y >= 0 ? y : y - 399) / 400;
        unsigned int yoe = (unsigned int)(y - era * 400);
        unsigned int doy = (153u * (m > 2 ? m - 3 : m + 9) + 2u) / 5u + d - 1u;
        unsigned int doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;

        return era * 146097 + (int32_t)doe - 719468;
}

#define DAYS_1904_TO_1970       24107           /* 66 years, 17 of them leap years */

uint32_t rv3028_to_mac_seconds(const struct rv3028_time *t)
{
        uint32_t days = (uint32_t)(days_from_civil(t->year, t->month, t->day) + DAYS_1904_TO_1970);

        return days * 86400u + t->hour * 3600u + t->min * 60u + t->sec;
}

void rv3028_from_mac_seconds(uint32_t mac_seconds, struct rv3028_time *t)
{
        uint32_t days = mac_seconds / 86400u, rem = mac_seconds % 86400u;
        int32_t z = (int32_t)days - DAYS_1904_TO_1970 + 719468;
        int32_t era = z / 146097;
        unsigned int doe = (unsigned int)(z - era * 146097);
        unsigned int yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
        unsigned int doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
        unsigned int mp = (5u * doy + 2u) / 153u;

        t->day = (uint8_t)(doy - (153u * mp + 2u) / 5u + 1u);
        t->month = (uint8_t)(mp < 10 ? mp + 3 : mp - 9);
        t->year = (uint16_t)(yoe + era * 400 + (t->month <= 2));
        t->hour = (uint8_t)(rem / 3600u);
        t->min = (uint8_t)(rem % 3600u / 60u);
        t->sec = (uint8_t)(rem % 60u);
        t->weekday = (uint8_t)((days + 5u) % 7u);       /* 1904-01-01 was a Friday; 0 = Sunday */
}

bool rv3028_set_time(const struct rv3028_time *t)
{
        uint8_t b[8];

        if (t->year < 2000 || t->year > 2099)
                return false;
        b[0] = REG_SECONDS;
        b[1] = to_bcd(t->sec);
        b[2] = to_bcd(t->min);
        b[3] = to_bcd(t->hour);
        b[4] = t->weekday % 7u;
        b[5] = to_bcd(t->day);
        b[6] = to_bcd(t->month);
        b[7] = to_bcd(t->year - 2000u);
        return i2c_write_timeout_us(RV_I2C, RV_ADDR, b, sizeof(b), false, 5000) == (int)sizeof(b);
}

bool rv3028_init(struct rv3028_time *now)
{
        uint8_t eeb, c1, st, t[7];

        /* After power-up the RAM mirror of 37h is valid only after the first EEPROM refresh (tPREFR ~66 ms,
         * EEbusy = 1 meanwhile, App Manual 3.15.6 / 4.6.7): wait for it before reading anything. */
        if (!rv_wait_eeprom() || !rv_read(REG_EEBACKUP, &eeb, 1) || !rv_read(REG_STATUS, &st, 1))
                return false;
        if ((eeb & EEB_TCE) || (eeb & EEB_BSM_MASK) != EEB_BSM_LSM) {
                /* stop the automatic refresh, then re-read the mirror so the value written back is current */
                if (!rv_read(REG_CONTROL1, &c1, 1) || !rv_write(REG_CONTROL1, c1 | C1_EERD) || !rv_wait_eeprom() ||
                    !rv_read(REG_EEBACKUP, &eeb, 1))
                        return false;
                uint8_t want = (uint8_t)((eeb & ~(EEB_TCE | EEB_BSM_MASK)) | EEB_BSM_LSM);   /* keeps EEOffset[0], BSIE, FEDE, TCR */
                printf("RV-3028: EEPROM backup 0x%02x -> 0x%02x (TCE 0, BSM LSM)\n", eeb, want);
                if (!rv_write(REG_EEBACKUP, want) || !rv_write(REG_EECMD, 0x00u) || !rv_write(REG_EECMD, 0x11u) ||
                    !rv_wait_eeprom() || !rv_write(REG_CONTROL1, c1 & (uint8_t)~C1_EERD))
                        return false;
        }
        if (st & ST_PORF) {
                printf("RV-3028: power-on reset flag set: time is not valid until set\n");
                rv3028_lost_power = 1;
                rv_write(REG_STATUS, st & (uint8_t)~ST_PORF);
        }
        if (!rv_read(REG_SECONDS, t, sizeof(t)))
                return false;
        if (now) {
                now->sec = bcd(t[0] & 0x7f);
                now->min = bcd(t[1] & 0x7f);
                now->hour = bcd(t[2] & 0x3f);
                now->weekday = t[3] & 0x07;
                now->day = bcd(t[4] & 0x3f);
                now->month = bcd(t[5] & 0x1f);
                now->year = (uint16_t)(2000u + bcd(t[6]));
                printf("RV-3028: %04u-%02u-%02u %02u:%02u:%02u\n", now->year, now->month, now->day,
                       now->hour, now->min, now->sec);
        }
        return true;
}
