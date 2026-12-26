#ifndef TRACKPAD_H
#define TRACKPAD_H

#include <stdbool.h>
#include <stdint.h>

/* Azoteq trackpad module (TPS48-P203, IQS572, B000 I2C firmware) and the click switch under it. See trackpad.c. */

/* Read with a debugger. 32-bit fields, so the offsets are simply 0, 4, 8, ... */
struct trackpad_status {
        uint32_t present;               /* 00  1 = set up and reporting */
        uint32_t product;               /* 04  58 = IQS572, 40 = IQS550, 52 = IQS525 */
        uint32_t project;               /* 08  15 = standard B000 firmware */
        uint32_t version;               /* 0c  major << 8 | minor */
        uint32_t reports;               /* 10  reports read */
        uint32_t errors;                /* 14  failed I2C transfers (one per back-off try while no module answers) */
        uint32_t resets_seen;           /* 18  set-ups done: 1 after boot, more = the module restarted or was replugged */
        uint32_t fingers;               /* 1c  in the last report */
        int32_t  x, y;                  /* 20, 24  last absolute position, module axes */
        int32_t  rel_x, rel_y;          /* 28, 2c  last movement, module axes */
        uint32_t click;                 /* 30  click switch, debounced, 1 = pressed */
        uint32_t button;                /* 34  what the Mac gets: click switch or tap */
        uint32_t taps;                  /* 38  taps turned into clicks */
        uint32_t state;                 /* 3c  enum in trackpad.c */
        uint32_t xy_config;             /* 40  register 0x0669 as the module had it stored */
        uint32_t res_x, res_y;          /* 44, 48  module resolution */
        uint32_t last_error;            /* 4c  1 no answer, 2 timeout, 3 bus held low, 4 short read, 5 wrong product; << 16: abort source */
        uint32_t info;                  /* 50  last System Info 0 << 8 | System Info 1 */
};

/* May be changed with a debugger while running. */
struct trackpad_tune {
        uint32_t orient;                /* TRACKPAD_SWAP_XY | TRACKPAD_INVERT_X | TRACKPAD_INVERT_Y */
        uint32_t gain_slow;             /* Mac pixels per mm of finger travel, x 10 */
        uint32_t gain_fast;
        uint32_t speed_slow;            /* mm/s: below this gain_slow, above speed_fast gain_fast, in between a straight line */
        uint32_t speed_fast;
        uint32_t tap_click;             /* 0 = taps do nothing */
};

#define TRACKPAD_SWAP_XY        1u
#define TRACKPAD_INVERT_X       2u      /* screen X, after the swap */
#define TRACKPAD_INVERT_Y       4u      /* screen Y, after the swap */

extern volatile struct trackpad_status trackpad_status;
extern volatile struct trackpad_tune trackpad_tune;

void trackpad_poll(void);               /* core 0 main loop, after core 1 has set up I2C0 and the codec; never waits */
bool trackpad_bus_busy(void);           /* a trackpad transfer is on I2C0 now (the codec check comes back later) */
void trackpad_bus_claim(void);          /* for other users of I2C0 on core 0: ends a running transfer, at most 2 ms */

#endif
