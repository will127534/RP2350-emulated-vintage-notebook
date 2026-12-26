/*
 * Notebook settings service for the Mac's "Notebook" app: trap $AFF1, selector in D0.w, results in D0.l.
 *
 *  0 version            D0 = 'VNB1'
 *  1 backlight get      D0 = level 0..8, -1 = not set since power-on
 *  2 backlight set      D1 = level 0..8
 *  3 Wi-Fi status       A0 -> 40 bytes: status, rssi, ip[4], Pascal ssid (len + 32); asks the ESP32 for a fresh one.
 *                       D0 = number of status frames so far (0 = the ESP32 has not answered yet)
 *  4 Wi-Fi scan start   D0 = 0, -1 if the link is full
 *  5 Wi-Fi scan result  A0 -> D1 entries of 36 bytes: rssi, open, Pascal ssid (len + 32).  D0 = count, -1 while scanning
 *  6 Wi-Fi join         A0 -> Pascal ssid, then Pascal password right after it.  D0 = 0 sent, -1 refused
 *  7 Wi-Fi forget
 *  8 Bluetooth status   A0 -> 36 bytes: state, why, rssi, Pascal name (len + 32); asks the ESP32 for a fresh one.
 *                       D0 = number of Bluetooth status frames so far (0 = no answer yet). States: wifi_link.h
 *  9 Bluetooth find     starts a search for mice in pairing mode (about 6 s).  D0 = 0, -1 if the link is full
 * 10 Bluetooth found    A0 -> D1 entries of 36 bytes: rssi, kind (1 = says it is a mouse), Pascal name (len + 32).
 *                       D0 = count, -1 while searching (gives up after 12 s: count 0)
 * 11 Bluetooth pair     D1 = index in that list.  D0 = 0 sent, -1 refused
 * 12 Bluetooth forget
 * 13 Chat key           A0 -> D1 bytes of room: the start of "Chat Key.txt" in the SD card's top folder, as it is in the file.
 *                       D0 = bytes copied, -1 = no card or no such file. The local copy is cleared; nothing logs it.
 *
 * Runs on the umac core (core 1), like the link's interrupt. The password is copied into the link's transmit ring only, and the
 * local copy is cleared; nothing logs it.
 */
#include <string.h>

#include "pico.h"
#include "pico/time.h"
#include "m68k.h"
#include "umac.h"
#include "machw.h"
#include "hid.h"
#include "wifi_link.h"
#if USE_SD_DISKS
#include "sd_disks.h"
#endif

extern uint8_t *ram_get_base(void);

/* The app's buffers sit near the top of the Mac's RAM. This was a fixed 4 MB mask: with 8 MB of RAM every answer
 * landed 4 MB below the app's buffer, so the app read blanks ("not connected", no networks found) and 40 bytes of some other
 * part of the Mac's memory were overwritten on each status poll. The size comes from the build now. */
_Static_assert((RAM_SIZE & (RAM_SIZE - 1)) == 0, "the guest address mask needs a power-of-two RAM size");
#define GUEST_RAM_MASK  ((uint32_t)RAM_SIZE - 1u)

static uint64_t bt_scan_us;

static uint8_t rd8(uint32_t a) { return ram_get_base()[a & GUEST_RAM_MASK]; }
static void wr8(uint32_t a, uint8_t v) { ram_get_base()[a & GUEST_RAM_MASK] = v; }

static void put_pstr(uint32_t a, const char *s, unsigned int n, unsigned int room)
{
        if (n > room)
                n = room;
        wr8(a, (uint8_t)n);
        for (unsigned int i = 0; i < room; i++)
                wr8(a + 1u + i, i < n ? (uint8_t)s[i] : 0u);
}

void umac_service_call(void)
{
        struct wifi_link_state *w = &wifi_link_state;
        uint32_t sel = m68k_get_reg(NULL, M68K_REG_D0) & 0xffffu;
        uint32_t d1 = m68k_get_reg(NULL, M68K_REG_D1);
        uint32_t a0 = m68k_get_reg(NULL, M68K_REG_A0);
        int32_t r = -1;

        switch (sel) {
        case 0:
                r = 0x564e4231;                 /* 'VNB1' */
                break;
        case 1:
                r = hid_kbd_backlight_get();
                break;
        case 2:
                hid_kbd_backlight_set((int)d1);
                r = 0;
                break;
        case 3: {
                static const uint8_t ask = 'S';
                wifi_link_send(&ask, 1);
                wr8(a0, w->status);
                wr8(a0 + 1, (uint8_t)w->rssi);
                for (int i = 0; i < 4; i++)
                        wr8(a0 + 2 + i, w->ip[i]);
                put_pstr(a0 + 6, w->ssid, w->ssid_len, 32);
                r = (int32_t)w->status_seq;
                break; }
        case 4: {
                static const uint8_t ask = 'C';
                if (wifi_link_send(&ask, 1)) {
                        w->scanning = 1;
                        w->scan_count = 0;
                        r = 0;
                }
                break; }
        case 5:
                if (w->scanning)
                        break;
                r = w->scan_count < d1 ? w->scan_count : (int32_t)d1;
                for (int i = 0; i < r; i++) {
                        uint32_t e = a0 + 36u * (uint32_t)i;
                        wr8(e, (uint8_t)w->net[i].rssi);
                        wr8(e + 1, w->net[i].open);
                        put_pstr(e + 2, w->net[i].ssid, w->net[i].len, 32);
                }
                break;
        case 6: {
                uint8_t f[1 + 1 + 32 + 1 + 64];
                unsigned int a = rd8(a0), b = rd8(a0 + 1 + a);
                if (a < 1 || a > 32 || b > 64)
                        break;
                f[0] = 'J';
                f[1] = (uint8_t)a;
                for (unsigned int i = 0; i < a; i++)
                        f[2 + i] = rd8(a0 + 1 + i);
                f[2 + a] = (uint8_t)b;
                for (unsigned int i = 0; i < b; i++)
                        f[3 + a + i] = rd8(a0 + 2 + a + i);
                r = wifi_link_send(f, 3 + a + b) ? 0 : -1;
                memset(f, 0, sizeof f);
                break; }
        case 7: {
                static const uint8_t ask = 'F';
                r = wifi_link_send(&ask, 1) ? 0 : -1;
                break; }
        case 8: {
                static const uint8_t ask[2] = { 'B', 's' };
                wifi_link_send(ask, 2);
                wr8(a0, w->bt_state);
                wr8(a0 + 1, w->bt_why);
                wr8(a0 + 2, (uint8_t)w->bt_rssi);
                put_pstr(a0 + 3, w->bt_name, w->bt_name_len, 32);
                r = (int32_t)w->bt_seq;
                break; }
        case 9: {
                static const uint8_t ask[2] = { 'B', 'c' };
                if (wifi_link_send(ask, 2)) {
                        w->bt_scanning = 1;
                        w->bt_count = 0;
                        bt_scan_us = time_us_64();
                        r = 0;
                }
                break; }
        case 10:
                if (w->bt_scanning) {
                        if (time_us_64() - bt_scan_us < 12000000u)
                                break;
                        w->bt_scanning = 0;     /* no answer: an ESP32 without Bluetooth, or it restarted */
                        w->bt_count = 0;
                }
                r = w->bt_count < d1 ? w->bt_count : (int32_t)d1;
                for (int i = 0; i < r; i++) {
                        uint32_t e = a0 + 36u * (uint32_t)i;
                        wr8(e, (uint8_t)w->bt_dev[i].rssi);
                        wr8(e + 1, w->bt_dev[i].kind);
                        put_pstr(e + 2, w->bt_dev[i].name, w->bt_dev[i].len, 32);
                }
                break;
        case 11: {
                uint8_t f[3] = { 'B', 'p', (uint8_t)d1 };
                r = d1 < WIFI_LINK_BT_DEVS && wifi_link_send(f, 3) ? 0 : -1;
                break; }
        case 12: {
                static const uint8_t ask[2] = { 'B', 'f' };
                r = wifi_link_send(ask, 2) ? 0 : -1;
                break; }
#if USE_SD_DISKS
        case 13: {
                static uint8_t t[256];       /* a key is under 200 characters */
                unsigned int room = d1 < sizeof t ? d1 : sizeof t;
                int n = sd_disks_read_small("Chat Key.txt", t, room);
                for (int i = 0; i < n; i++)
                        wr8(a0 + (uint32_t)i, t[i]);
                memset(t, 0, sizeof t);
                r = n;
                break; }
#endif
        }
        m68k_set_reg(M68K_REG_D0, (uint32_t)r);
}
