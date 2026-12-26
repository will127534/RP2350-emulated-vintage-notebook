/* Simulated USB host stack. Devices on the notebook: the CH334F hub (upstream reached from the RP2350 only
 * when the TS3USB221A switches select it, i.e. USB_HOST_EN high per the netlist and the switch truth table),
 * the keyboard controller on hub port 4 (STM32F042 running QMK: a boot-protocol keyboard) and, optionally, a
 * USB mouse plugged into a USB-C port behind the hub. Reports come from the scenario (sim_main.c). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "sim.h"
#include "sim_internal.h"
#include "pico.h"
#include "tusb.h"
#include "host/hcd.h"

enum { ADDR_HUB = 1, ADDR_KBD = 2, ADDR_MOUSE = 3 };

static bool host_up;
static bool path_up;
static bool mounted;
static uint64_t path_since_ns;
static bool armed[4];
bool sim_usb_mouse_present = true;

struct rep { uint8_t addr; uint8_t len; uint8_t data[8]; };
static struct rep q[256];
static volatile unsigned qh, qt;
static CRITICAL_SECTION qlock;

void sim_usb_init(void)
{
        InitializeCriticalSection(&qlock);
        int g = sim_wiring_usbpath_gpio();
        sim_note("usb", "select_gpio", "%d", g);
        if (g < 0)
                sim_fail("usb", "no GPIO selects the USB switches in the netlist; the hub cannot be reached");
        else if (!sim_wiring_usbpath_to_hub(1) && !sim_wiring_usbpath_to_hub(0))
                sim_fail("usb", "neither setting of GPIO%d connects the RP2350 USB to the hub upstream port", g);
}

static void queue(uint8_t addr, const uint8_t *d, uint8_t len)
{
        EnterCriticalSection(&qlock);
        if (qh - qt < 256) {
                struct rep *r = &q[qh % 256];
                r->addr = addr;
                r->len = len;
                memcpy(r->data, d, len);
                qh++;
        }
        LeaveCriticalSection(&qlock);
}

void sim_usb_inject_key(uint8_t modifier, const uint8_t keys[6])
{
        uint8_t r[8] = { modifier, 0, keys[0], keys[1], keys[2], keys[3], keys[4], keys[5] };
        queue(ADDR_KBD, r, 8);
}

void sim_usb_inject_mouse(int dx, int dy, int buttons)
{
        if (!sim_usb_mouse_present)
                return;
        while (dx || dy || buttons >= 0) {
                int sx = dx > 127 ? 127 : dx < -127 ? -127 : dx;
                int sy = dy > 127 ? 127 : dy < -127 ? -127 : dy;
                uint8_t r[5] = { (uint8_t)(buttons < 0 ? 0 : buttons), (uint8_t)(int8_t)sx, (uint8_t)(int8_t)sy, 0, 0 };
                queue(ADDR_MOUSE, r, 5);
                dx -= sx;
                dy -= sy;
                if (!dx && !dy)
                        break;
        }
}

bool tusb_init(uint8_t rhport, const tusb_rhport_init_t *init)
{
        if (rhport != 0 || !init)
                return false;
        if (init->role == TUSB_ROLE_HOST) {
                host_up = true;
                sim_log("usb", "host stack started");
                return true;
        }
        sim_log("usb", "device role requested: not modelled");
        return false;
}
bool tusb_inited(void) { return host_up; }
bool tuh_init(uint8_t rhport) { tusb_rhport_init_t i = { .role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_AUTO }; return tusb_init(rhport, &i); }
bool tuh_inited(void) { return host_up; }
bool tuh_mounted(uint8_t a) { return mounted && a >= ADDR_HUB && a <= ADDR_MOUSE; }

static void unmount_all(void)
{
        if (!mounted)
                return;
        mounted = false;
        tuh_event_hook_cb(0, HCD_EVENT_DEVICE_REMOVE, false);
        if (sim_usb_mouse_present)
                tuh_hid_umount_cb(ADDR_MOUSE, 0);
        tuh_hid_umount_cb(ADDR_KBD, 0);
        tuh_umount_cb(ADDR_KBD);
        if (sim_usb_mouse_present)
                tuh_umount_cb(ADDR_MOUSE);
        tuh_umount_cb(ADDR_HUB);
        memset(armed, 0, sizeof(armed));
        sim_log("usb", "devices unmounted");
}

bool tuh_deinit(uint8_t rhport)
{
        (void)rhport;
        unmount_all();
        host_up = false;
        path_up = false;
        sim_log("usb", "host stack stopped");
        return true;
}

/* QMK keyboard boot report descriptor is not needed: boot protocol */
void tuh_task(void)
{
        sim_hw_access();
        if (!host_up)
                return;
        int g = sim_wiring_usbpath_gpio();
        int lvl = g >= 0 ? sim_pin_level(g) : 0;
        bool up = g >= 0 && sim_wiring_usbpath_to_hub(lvl);
        uint64_t now = sim_now_ns();
        if (up != path_up) {
                path_up = up;
                path_since_ns = now;
                sim_log("usb", "USB switches: GPIO%d = %d -> RP2350 USB %s the hub", g, lvl, up ? "reaches" : "does not reach");
                if (!up)
                        unmount_all();
        }
        if (path_up && !mounted && now - path_since_ns > 150000000ull) {
                /* hub enumerates, then its ports (CH334F; ~100 ms each is typical, not modelled) */
                mounted = true;
                tuh_event_hook_cb(0, HCD_EVENT_DEVICE_ATTACH, false);   /* root port: the hub */
                tuh_mount_cb(ADDR_HUB);
                tuh_mount_cb(ADDR_KBD);
                tuh_hid_mount_cb(ADDR_KBD, 0, NULL, 0);
                if (sim_usb_mouse_present) {
                        tuh_mount_cb(ADDR_MOUSE);
                        tuh_hid_mount_cb(ADDR_MOUSE, 0, NULL, 0);
                }
                sim_note("usb", "enumerated", "hub, keyboard (hub port 4)%s", sim_usb_mouse_present ? ", mouse" : "");
                sim_log("usb", "enumerated hub, keyboard%s", sim_usb_mouse_present ? ", mouse" : "");
        }
        if (!mounted)
                return;
        for (int n = 0; n < 8 && qt != qh; n++) {
                struct rep r;
                EnterCriticalSection(&qlock);
                r = q[qt % 256];
                if (!armed[r.addr]) {
                        LeaveCriticalSection(&qlock);
                        break;
                }
                qt++;
                LeaveCriticalSection(&qlock);
                armed[r.addr] = false;
                tuh_hid_report_received_cb(r.addr, 0, r.data, r.len);
        }
}

uint8_t tuh_hid_interface_protocol(uint8_t a, uint8_t idx)
{
        (void)idx;
        return a == ADDR_KBD ? HID_ITF_PROTOCOL_KEYBOARD : a == ADDR_MOUSE ? HID_ITF_PROTOCOL_MOUSE : HID_ITF_PROTOCOL_NONE;
}

bool tuh_hid_receive_report(uint8_t a, uint8_t idx)
{
        (void)idx;
        if (a > ADDR_MOUSE || !mounted)
                return false;
        armed[a] = true;
        return true;
}

uint8_t tuh_hid_parse_report_descriptor(tuh_hid_report_info_t *arr, uint8_t n, uint8_t const *desc, uint16_t len)
{
        (void)arr; (void)n; (void)desc; (void)len;
        return 0;
}

bool tud_deinit(uint8_t rhport) { (void)rhport; return true; }
bool tud_disconnect(void) { return true; }
void tud_task(void) {}

__attribute__((weak)) void tuh_mount_cb(uint8_t a) { (void)a; }
__attribute__((weak)) void tuh_umount_cb(uint8_t a) { (void)a; }
__attribute__((weak)) void tuh_event_hook_cb(uint8_t r, uint32_t e, bool i) { (void)r; (void)e; (void)i; }
