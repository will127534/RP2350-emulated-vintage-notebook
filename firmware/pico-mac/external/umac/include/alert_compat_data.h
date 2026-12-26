/* Stand-in: no sounds. The four alert sounds of the Mac Plus build (Quack, Droplet, Wild Eep, Sosumi) are Apple's and are
 * not in this repository. ../../../tools/generate_alert_compat_header.py writes this file with them from your own System disk
 * image. The PowerBook 100 build does not need them: System 7.1 plays its alerts itself. */
#ifndef ALERT_COMPAT_DATA_H
#define ALERT_COMPAT_DATA_H

#include <stddef.h>
#include <stdint.h>

#define ALERT_COMPAT_SAMPLE_RATE_HZ 22254u

struct alert_compat_sound {
        uint16_t id;
        const char *name;
        uint32_t sample_count;
        const uint8_t *samples;
};

static inline const struct alert_compat_sound *alert_compat_find(uint16_t id)
{
        (void)id;
        return NULL;
}

#endif
