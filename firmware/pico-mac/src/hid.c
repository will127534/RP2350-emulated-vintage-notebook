/*
 * Derived from pico-examples/usb/host/host_cdc_msc_hid/hid_app.c, which is
 * Copyright (c) 2021, Ha Thach (tinyusb.org)
 * Further changes are Copyright 2024 Matt Evans
 *
 * The MIT License (MIT)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include <stdio.h>
#include <string.h>

#include "bsp/rp2040/board.h"
#include "pico/sync.h"
#include "tusb.h"

#include "hid.h"
#include "kbd.h"
#include "wifi_link.h"

//--------------------------------------------------------------------+
// MACRO TYPEDEF CONSTANT ENUM DECLARATION
//--------------------------------------------------------------------+

// If your host terminal support ansi escape code such as TeraTerm
// it can be use to simulate mouse cursor movement within terminal
#define USE_ANSI_ESCAPE   0

#define MAX_REPORT  4
#define HID_MOUSE_BASE_METRIC_SUM      (512 + 342)
#define HID_MOUSE_GAIN_Q8              (((DISP_WIDTH + DISP_HEIGHT) * 256 + (HID_MOUSE_BASE_METRIC_SUM / 2)) / HID_MOUSE_BASE_METRIC_SUM)
#define HID_MOUSE_DOMINANT_RATIO       4
#define HID_MOUSE_ORTHO_NOISE_MAX      2

static uint8_t const keycode2ascii[128][2] =  { HID_KEYCODE_TO_ASCII };

// Each HID instance can has multiple reports
static struct
{
        uint8_t report_count;
        tuh_hid_report_info_t report_info[MAX_REPORT];
} hid_info[CFG_TUH_HID];

static void process_kbd_report(hid_keyboard_report_t const *report);
static void process_mouse_report(hid_mouse_report_t const * report);
static void process_generic_report(uint8_t dev_addr, uint8_t instance, uint8_t const* report, uint16_t len);

volatile uint32_t hid_mount_count = 0;
volatile uint32_t hid_report_count = 0;
static uint32_t mouse_report_log_count = 0;

static critical_section_t mouse_lock;
static int mouse_pending_dx = 0;
static int mouse_pending_dy = 0;
static int mouse_button_state = 0;
static int mouse_pad_button = 0;
static int mouse_frac_dx_q8 = 0;
static int mouse_frac_dy_q8 = 0;

static int abs_i(int value)
{
        return value < 0 ? -value : value;
}

static void hid_mouse_scale_report(int raw_dx, int raw_dy, int *guest_dx, int *guest_dy)
{
        int dx = raw_dx;
        int dy = raw_dy;
        int ax = abs_i(dx);
        int ay = abs_i(dy);

        /* Real USB mice often leak +/-1..2 counts on the orthogonal axis during
         * a fast straight sweep. Dropping that small cross-axis noise avoids the
         * guest quadrature path starting a horizontal move with a diagonal nudge.
         */
        if (ax >= ay * HID_MOUSE_DOMINANT_RATIO && ay <= HID_MOUSE_ORTHO_NOISE_MAX) {
                dy = 0;
        } else if (ay >= ax * HID_MOUSE_DOMINANT_RATIO && ax <= HID_MOUSE_ORTHO_NOISE_MAX) {
                dx = 0;
        }

        /* The guest desktop is larger than the original 512x342 Mac baseline,
         * so preserve a similar physical sweep distance by applying a fixed-point
         * gain and carrying sub-pixel remainder forward across reports.
         */
        mouse_frac_dx_q8 += dx * HID_MOUSE_GAIN_Q8;
        mouse_frac_dy_q8 += dy * HID_MOUSE_GAIN_Q8;

        *guest_dx = mouse_frac_dx_q8 / 256;
        *guest_dy = mouse_frac_dy_q8 / 256;
        mouse_frac_dx_q8 -= *guest_dx * 256;
        mouse_frac_dy_q8 -= *guest_dy * 256;
}

void hid_mouse_init(void)
{
        critical_section_init(&mouse_lock);
}

/* Bluetooth mouse (through the ESP32, wifi_link.c): same gain as a USB mouse, its own remainder: this runs on the umac core,
 * the USB reports on the other one. The gain can be changed from the debugger. */
volatile int hid_ble_gain_q8 = HID_MOUSE_GAIN_Q8;

void hid_mouse_consume(int *dx, int *dy, int *button)
{
        static int frac_dx_q8, frac_dy_q8;
        int bx, by, bb;

        wifi_link_mouse_take(&bx, &by, &bb);
        frac_dx_q8 += bx * hid_ble_gain_q8;
        frac_dy_q8 += by * hid_ble_gain_q8;
        bx = frac_dx_q8 / 256;
        by = frac_dy_q8 / 256;
        frac_dx_q8 -= bx * 256;
        frac_dy_q8 -= by * 256;

        critical_section_enter_blocking(&mouse_lock);
        *dx = mouse_pending_dx + bx;
        *dy = mouse_pending_dy + by;
        *button = mouse_button_state | mouse_pad_button | bb;
        mouse_pending_dx = 0;
        mouse_pending_dy = 0;
        critical_section_exit(&mouse_lock);
}

void hid_mouse_inject_move(int dx, int dy)
{
        critical_section_enter_blocking(&mouse_lock);
        mouse_pending_dx += dx;
        mouse_pending_dy += dy;
        critical_section_exit(&mouse_lock);
}

void hid_mouse_inject_button(int button)
{
        critical_section_enter_blocking(&mouse_lock);
        mouse_button_state = !!button;
        critical_section_exit(&mouse_lock);
}

void hid_mouse_set_pad_button(int button)
{
        critical_section_enter_blocking(&mouse_lock);
        mouse_pad_button = !!button;
        critical_section_exit(&mouse_lock);
}

/* Keyboard backlight (notebook keyboard, QMK keebdeck_basic with the vnb keymap): the level travels in the keyboard LED
 * report, bits 4..7 = level + 1 (1..9 = level 0..8; 0 = no request, so a plain keyboard just sees its LEDs off).
 * Set from the settings app on core 1, sent here on core 0 where TinyUSB runs. */
static volatile int kbd_bl_target = -1;
static int kbd_bl_sent = -1;
static uint8_t kbd_addr, kbd_inst, kbd_mounted;

void hid_kbd_backlight_set(int level)
{
        if (level >= 0 && level <= 8)
                kbd_bl_target = level;
}

int hid_kbd_backlight_get(void)
{
        return kbd_bl_target;
}

void hid_app_task(void)
{
        static uint8_t report;
        int t = kbd_bl_target;

        if (!kbd_mounted || t < 0 || t == kbd_bl_sent)
                return;
        report = (uint8_t)((t + 1) << 4);
        if (tuh_hid_set_report(kbd_addr, kbd_inst, 0, HID_REPORT_TYPE_OUTPUT, &report, 1))
                kbd_bl_sent = t;
}

//--------------------------------------------------------------------+
// TinyUSB Callbacks
//--------------------------------------------------------------------+

// Invoked when device with hid interface is mounted
// Report descriptor is also available for use. tuh_hid_parse_report_descriptor()
// can be used to parse common/simple enough descriptor.
// Note: if report descriptor length > CFG_TUH_ENUMERATION_BUFSIZE, it will be skipped
// therefore report_desc = NULL, desc_len = 0
void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance, uint8_t const* desc_report, uint16_t desc_len)
{
        hid_mount_count++;

        // Interface protocol (hid_interface_protocol_enum_t)
        const char* protocol_str[] = { "None", "Keyboard", "Mouse" };
        uint8_t const itf_protocol = tuh_hid_interface_protocol(dev_addr, instance);
        (void)protocol_str;

        printf("USB HID mount addr=%u inst=%u proto=%s desc_len=%u\n",
               (unsigned int)dev_addr,
               (unsigned int)instance,
               protocol_str[(itf_protocol <= HID_ITF_PROTOCOL_MOUSE) ? itf_protocol : 0],
               (unsigned int)desc_len);

        // By default host stack will use activate boot protocol on supported interface.
        // Therefore for this simple example, we only need to parse generic report descriptor (with built-in parser)
        if (itf_protocol == HID_ITF_PROTOCOL_KEYBOARD) {
                kbd_addr = dev_addr;
                kbd_inst = instance;
                kbd_mounted = 1;
                kbd_bl_sent = -1;               /* send the level again: the keyboard may have restarted */
        }
        if ( itf_protocol == HID_ITF_PROTOCOL_NONE )
        {
                hid_info[instance].report_count = tuh_hid_parse_report_descriptor(hid_info[instance].report_info, MAX_REPORT, desc_report, desc_len);
        }

        // request to receive report
        // tuh_hid_report_received_cb() will be invoked when report is available
        if ( !tuh_hid_receive_report(dev_addr, instance) )
        {
                puts("HID receive request failed");
        }
}

// Invoked when device with hid interface is un-mounted
void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance)
{
        if (hid_mount_count)
                hid_mount_count--;
        if (kbd_mounted && dev_addr == kbd_addr && instance == kbd_inst)
                kbd_mounted = 0;
        printf("USB HID unmount addr=%u inst=%u\n",
               (unsigned int)dev_addr,
               (unsigned int)instance);
        (void)dev_addr;
        (void)instance;
}

// Invoked when received report from device via interrupt endpoint
void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance, uint8_t const* report, uint16_t len)
{
        hid_report_count++;
        uint8_t const itf_protocol = tuh_hid_interface_protocol(dev_addr, instance);

        switch (itf_protocol)
        {
        case HID_ITF_PROTOCOL_KEYBOARD:
                TU_LOG2("HID receive boot keyboard report\r\n");
                process_kbd_report( (hid_keyboard_report_t const*) report );
                break;

        case HID_ITF_PROTOCOL_MOUSE:
                TU_LOG2("HID receive boot mouse report\r\n");
                process_mouse_report( (hid_mouse_report_t const*) report );
                break;

        default:
                // Generic report requires matching ReportID and contents with previous parsed report info
                process_generic_report(dev_addr, instance, report, len);
                break;
        }

        // continue to request to receive report
        if ( !tuh_hid_receive_report(dev_addr, instance) )
        {
                puts("HID receive request failed");
        }
}

//--------------------------------------------------------------------+
// Keyboard
//--------------------------------------------------------------------+

static inline bool find_key_in_report(hid_keyboard_report_t const *report, uint8_t keycode)
{
        for(uint8_t i=0; i<6; i++)
        {
                if (report->keycode[i] == keycode)  return true;
        }

        return false;
}

static void process_kbd_report(hid_keyboard_report_t const *report)
{
        /* Previous report is stored to compare against for key release: */
        static hid_keyboard_report_t prev_report = { 0, 0, {0} };

        for(uint8_t i=0; i<6; i++) {
                if (report->keycode[i]) {
                        if (find_key_in_report(&prev_report, report->keycode[i])) {
                                /* Key held */
                        } else {
                                /* printf("Key pressed: %02x\n", report->keycode[i]); */
                                kbd_queue_push(report->keycode[i], true);
                        }
                }
                if (prev_report.keycode[i] && !find_key_in_report(report, prev_report.keycode[i])) {
                        /* printf("Key released: %02x\n", prev_report.keycode[i]); */
                        kbd_queue_push(prev_report.keycode[i], false);
                }
        }
        uint8_t mod_change = report->modifier ^ prev_report.modifier;
        if (mod_change) {
                uint8_t mp = mod_change & report->modifier;
                uint8_t mr = mod_change & prev_report.modifier;
                if (mp) {
                        /* printf("Modifiers pressed %02x\n", mp); */
                        mp = (mp | (mp >> 4)) & 0xf; /* Don't care if left or right :P */
                        if (mp & 1)
                                kbd_queue_push(HID_KEY_CONTROL_LEFT, true);
                        if (mp & 2)
                                kbd_queue_push(HID_KEY_SHIFT_LEFT, true);
                        if (mp & 4)
                                kbd_queue_push(HID_KEY_ALT_LEFT, true);
                        if (mp & 8)
                                kbd_queue_push(HID_KEY_GUI_LEFT, true);
                }
                if (mr) {
                        /* printf("Modifiers released %02x\n", mr); */
                        mr = (mr | (mr >> 4)) & 0xf;
                        if (mr & 1)
                                kbd_queue_push(HID_KEY_CONTROL_LEFT, false);
                        if (mr & 2)
                                kbd_queue_push(HID_KEY_SHIFT_LEFT, false);
                        if (mr & 4)
                                kbd_queue_push(HID_KEY_ALT_LEFT, false);
                        if (mr & 8)
                                kbd_queue_push(HID_KEY_GUI_LEFT, false);
                }
        }
        prev_report = *report;
}

/* The notebook's keyboard read over I2C (src/kbd_i2c.c) comes in here, as the same boot report USB delivers. */
bool hid_kbd_usb_mounted(void)
{
        return kbd_mounted;
}

/* The USB host side was switched off (the board becomes a USB device): TinyUSB sends no unmount for that. */
void hid_usb_host_gone(void)
{
        kbd_mounted = 0;
}

void hid_kbd_report(uint8_t modifiers, const uint8_t keys[6])
{
        hid_keyboard_report_t r = { .modifier = modifiers };

        memcpy(r.keycode, keys, 6);
        process_kbd_report(&r);
}

//--------------------------------------------------------------------+
// Mouse
//--------------------------------------------------------------------+

static void process_mouse_report(hid_mouse_report_t const * report)
{
        int guest_dx;
        int guest_dy;

        if (mouse_report_log_count < 8) {
                printf("USB mouse report buttons=%u x=%d y=%d wheel=%d\n",
                       (unsigned int)report->buttons,
                       (int)report->x,
                       (int)report->y,
                       (int)report->wheel);
                mouse_report_log_count++;
        }
        hid_mouse_scale_report((int)report->x, (int)report->y, &guest_dx, &guest_dy);
        critical_section_enter_blocking(&mouse_lock);
        mouse_button_state = !!(report->buttons & MOUSE_BUTTON_LEFT);
        mouse_pending_dx += guest_dx;
        mouse_pending_dy += guest_dy;
        critical_section_exit(&mouse_lock);
}

//--------------------------------------------------------------------+
// Generic Report
//--------------------------------------------------------------------+
static void process_generic_report(uint8_t dev_addr, uint8_t instance, uint8_t const* report, uint16_t len)
{
        (void) dev_addr;

        uint8_t const rpt_count = hid_info[instance].report_count;
        tuh_hid_report_info_t* rpt_info_arr = hid_info[instance].report_info;
        tuh_hid_report_info_t* rpt_info = NULL;

        if ( rpt_count == 1 && rpt_info_arr[0].report_id == 0)
        {
                // Simple report without report ID as 1st byte
                rpt_info = &rpt_info_arr[0];
        }else
        {
                // Composite report, 1st byte is report ID, data starts from 2nd byte
                uint8_t const rpt_id = report[0];

                // Find report id in the arrray
                for(uint8_t i=0; i<rpt_count; i++)
                {
                        if (rpt_id == rpt_info_arr[i].report_id )
                        {
                                rpt_info = &rpt_info_arr[i];
                                break;
                        }
                }

                report++;
                len--;
        }

        if (!rpt_info)
        {
                printf("Couldn't find the report info for this report !\r\n");
                return;
        }

        // For complete list of Usage Page & Usage checkout src/class/hid/hid.h. For examples:
        // - Keyboard                     : Desktop, Keyboard
        // - Mouse                        : Desktop, Mouse
        // - Gamepad                      : Desktop, Gamepad
        // - Consumer Control (Media Key) : Consumer, Consumer Control
        // - System Control (Power key)   : Desktop, System Control
        // - Generic (vendor)             : 0xFFxx, xx
        if ( rpt_info->usage_page == HID_USAGE_PAGE_DESKTOP )
        {
                switch (rpt_info->usage)
                {
                case HID_USAGE_DESKTOP_KEYBOARD:
                        TU_LOG1("HID receive keyboard report\r\n");
                        // Assume keyboard follow boot report layout
                        process_kbd_report( (hid_keyboard_report_t const*) report );
                        break;

                case HID_USAGE_DESKTOP_MOUSE:
                        TU_LOG1("HID receive mouse report\r\n");
                        // Assume mouse follow boot report layout
                        process_mouse_report( (hid_mouse_report_t const*) report );
                        break;

                default: break;
                }
        }
}
