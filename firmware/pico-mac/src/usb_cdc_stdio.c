#include "usb_cdc_stdio.h"

#include <string.h>

#include "pico/mutex.h"
#include "pico/stdio.h"
#include "pico/stdio/driver.h"
#include "pico/time.h"
#include "tusb.h"

static mutex_t usb_stdio_mutex;
static bool usb_stdio_registered;
static bool usb_stdio_active;

static bool usb_cdc_ready(void)
{
        return usb_stdio_active && tud_inited() && tud_ready();
}

static void usb_stdio_out_chars(const char *buf, int length)
{
        if (!usb_cdc_ready())
                return;

        if (!mutex_try_enter_block_until(&usb_stdio_mutex, make_timeout_time_ms(PICO_STDIO_DEADLOCK_TIMEOUT_MS)))
                return;

        if (usb_cdc_ready()) {
                while (length > 0) {
                        uint32_t available = tud_cdc_write_available();
                        if (!available) {
                                if (get_core_num() != 0)        /* USB runs on core 0 only (the card's blocks go through it) */
                                        break;
                                tud_task();
                                tud_cdc_write_flush();
                                available = tud_cdc_write_available();
                                if (!available)
                                        break;
                        }

                        uint32_t chunk = (uint32_t)length;
                        if (chunk > available)
                                chunk = available;

                        uint32_t written = tud_cdc_write(buf, chunk);
                        if (!written)
                                break;

                        buf += written;
                        length -= (int)written;
                }

                tud_cdc_write_flush();
        }

        mutex_exit(&usb_stdio_mutex);
}

static void usb_stdio_out_flush(void)
{
        if (!usb_stdio_active || !tud_inited())
                return;

        if (!mutex_try_enter_block_until(&usb_stdio_mutex, make_timeout_time_ms(PICO_STDIO_DEADLOCK_TIMEOUT_MS)))
                return;

        if (usb_stdio_active && tud_inited())
                tud_cdc_write_flush();

        mutex_exit(&usb_stdio_mutex);
}

static int usb_stdio_in_chars(char *buf, int length)
{
        int rc = PICO_ERROR_NO_DATA;

        if (!usb_stdio_active || !tud_inited())
                return rc;

        if (!mutex_try_enter_block_until(&usb_stdio_mutex, make_timeout_time_ms(PICO_STDIO_DEADLOCK_TIMEOUT_MS)))
                return rc;

        if (usb_stdio_active && tud_inited() && tud_cdc_available()) {
                int count = (int)tud_cdc_read(buf, (uint32_t)length);
                rc = count ? count : PICO_ERROR_NO_DATA;
        }

        mutex_exit(&usb_stdio_mutex);
        return rc;
}

static stdio_driver_t usb_stdio = {
        .out_chars = usb_stdio_out_chars,
        .out_flush = usb_stdio_out_flush,
        .in_chars = usb_stdio_in_chars,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
        .crlf_enabled = true,
#endif
};

void usb_cdc_stdio_init(void)
{
        if (usb_stdio_registered)
                return;

        mutex_init(&usb_stdio_mutex);
        stdio_set_driver_enabled(&usb_stdio, true);
        usb_stdio_registered = true;
}

void usb_cdc_stdio_set_active(bool active)
{
        if (!usb_stdio_registered) {
                usb_stdio_active = active;
                return;
        }

        mutex_enter_blocking(&usb_stdio_mutex);
        usb_stdio_active = active;
        if (!active && tud_inited())
                tud_cdc_write_flush();
        mutex_exit(&usb_stdio_mutex);
}

void usb_cdc_stdio_task(void)
{
        if (!usb_stdio_active || !tud_inited())
                return;

        if (mutex_try_enter(&usb_stdio_mutex, NULL)) {
                tud_task();
                mutex_exit(&usb_stdio_mutex);
        }
}
