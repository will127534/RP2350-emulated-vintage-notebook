/*
 * The notebook's own keyboard read over I2C0.
 *
 * The keyboard controller (STM32F042, QMK keebdeck_basic with the vnb keymap) is a USB keyboard on hub port 4, and that
 * is how the keys come while this board is a USB host. The RP2350 has one USB port: when it works as a USB device on
 * port A the hub is off the bus. From 2026-12-21 the vnb keymap also answers on I2C0 (its PB6 / PB7, wired there from
 * the start) as a slave at 0x42:
 *   read:  count, ~count, modifiers, six key codes (USB HID usage codes, the boot report), check
 *          count goes up by one with every change of the report; check = XOR of the nine bytes before it ^ 0x5A
 *   write: one byte, the same as the keyboard LED report (bits 4..7 = backlight level + 1, 0xF0 = ST bootloader)
 * The keyboard never stretches the clock, so a byte it could not supply in time arrives as 0xFF: both check fields
 * must hold or the read is dropped and the next poll tries again.
 *
 * Runs on core 0 with the other users of I2C0 (trackpad, codec, RTC). A poll is a 2-byte read every 10 ms (0.3 ms on
 * the 100 kHz bus); the whole report is read only when the count has moved. While a USB keyboard is mounted the keys
 * come from USB and this only looks every 2 s whether the keyboard answers.
 */
#include <string.h>
#include "hardware/i2c.h"
#include "pico/time.h"
#include "kbd_i2c.h"

#define KB_I2C          i2c0
#define KB_ADDR         0x42u
#define KB_LEN          10u

extern bool hid_kbd_usb_mounted(void);
extern void hid_kbd_report(uint8_t modifiers, const uint8_t keys[6]);
extern int hid_kbd_backlight_get(void);

/* for the debugger */
volatile struct kbd_i2c_status {
        uint32_t present;               /* the keyboard answered the last poll */
        uint32_t polls, reports, bad;   /* short reads, whole reports taken, reads dropped on a check */
        uint32_t source;                /* 1: the Mac's keys come from here now, 0: from USB */
        uint8_t last[12];               /* the last whole report */
} kbd_i2c_status;
volatile uint32_t kbd_i2c_send;         /* debugger: 0x100 | byte = write that byte to the keyboard once */

static bool check(const uint8_t *r)
{
        uint8_t x = 0x5a;

        for (unsigned int i = 0; i < KB_LEN - 1u; i++)
                x ^= r[i];
        return (uint8_t)(r[0] ^ r[1]) == 0xffu && x == r[KB_LEN - 1u];
}

void kbd_i2c_poll(void)
{
        static uint32_t next_us;
        static int have_count = -1, level_sent = -1;
        static bool was_source;
        uint8_t r[KB_LEN];
        uint32_t now = time_us_32();
        bool usb = hid_kbd_usb_mounted();

        if ((int32_t)(now - next_us) < 0)
                return;
        next_us = now + (usb || !kbd_i2c_status.present ? (usb ? 2000000u : 500000u) : 10000u);

        if (kbd_i2c_send & 0x100u) {
                uint8_t b = (uint8_t)kbd_i2c_send;

                kbd_i2c_send = 0;
                i2c_write_timeout_us(KB_I2C, KB_ADDR, &b, 1, false, 2000);
        }
        kbd_i2c_status.polls++;
        if (i2c_read_timeout_us(KB_I2C, KB_ADDR, r, 2, false, 2000) != 2) {
                kbd_i2c_status.present = 0;
                if (was_source) {               /* keyboard gone with keys down: let them go */
                        static const uint8_t none[6];
                        hid_kbd_report(0, none);
                        was_source = false;
                }
                kbd_i2c_status.source = 0;
                have_count = -1;
                return;
        }
        kbd_i2c_status.present = 1;
        kbd_i2c_status.source = !usb;
        if (usb) {
                was_source = false;
                have_count = -1;                /* read the whole report again when USB goes away */
                level_sent = -1;
                return;
        }
        if ((uint8_t)(r[0] ^ r[1]) != 0xffu) {
                kbd_i2c_status.bad++;
                return;
        }
        if (have_count != r[0]) {
                if (i2c_read_timeout_us(KB_I2C, KB_ADDR, r, KB_LEN, false, 4000) != (int)KB_LEN || !check(r)) {
                        kbd_i2c_status.bad++;
                        return;
                }
                have_count = r[0];
                memcpy((void *)kbd_i2c_status.last, r, KB_LEN);
                kbd_i2c_status.reports++;
                hid_kbd_report(r[2], r + 3);
                was_source = true;
        }
        {
                int level = hid_kbd_backlight_get();    /* over USB this travels in the LED report (hid.c) */

                if (level >= 0 && level != level_sent) {
                        uint8_t b = (uint8_t)((level + 1) << 4);

                        if (i2c_write_timeout_us(KB_I2C, KB_ADDR, &b, 1, false, 2000) == 1)
                                level_sent = level;
                }
        }
}
