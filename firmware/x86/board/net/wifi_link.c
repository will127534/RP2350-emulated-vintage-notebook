/*
 * Mac modem port (SCC channel A) to the ESP32-C3 Wi-Fi modem, notebook mainboard only.
 *
 * Everything runs on the umac core: the SCC callbacks in thread context, the UART interrupt on the same core's NVIC, so the
 * rings need no cross-core care. UART1 does RTS/CTS in hardware. If the Mac stops reading, the RX ring fills, the RX interrupt
 * is masked, the FIFO fills and RTS stops the ESP32: nothing is lost.
 *
 * 0x10 is an escape in both directions (wifi_modem/idf/main/main.cpp): a modem byte 0x10 travels as 10 10, and 10 02 <len> <payload> is a
 * control frame between the notebook's settings app (through the umac service trap) and the ESP32.
 *
 * The Mac's serial driver does XON / XOFF flow control: when its buffer fills it sends 0x13 and expects the modem to stop until 0x11. The ESP32
 * asks the Mac (PPP async map) to escape 0x11 / 0x13 inside its frames, so a raw one is flow control: it is taken out here and holds back the bytes
 * for the Mac; the ring then fills and RTS stops the ESP32. Without this a fast burst (the modem's own test card) overflowed the driver.
 */
#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "hardware/uart.h"

#include "hw.h"
#include "umac.h"
#include "wifi_link.h"
#include <string.h>

#if defined(VINTAGE_NOTEBOOK_RP2350B)

#define LINK_BAUD       460800          /* wifi_modem/idf/main/main.cpp BAUD */
#define RXN             8192u
#define TXN             2048u

#define DLE             0x10
#define STX             0x02

static uint8_t rxb[RXN], txb[TXN];
static volatile uint32_t rxh, rxt, txh, txt;
volatile uint32_t wifi_link_rx_bytes, wifi_link_tx_bytes;       /* for the debugger */
struct wifi_link_state wifi_link_state;
volatile uint32_t wifi_link_xonxoff[2];                        /* XON / XOFF from the Mac, for the debugger */
volatile uint32_t wifi_link_rx_xonxoff;                         /* raw 0x11 / 0x13 sent to the Mac (would pause the Mac's own sending) */
static volatile bool mac_xoff;                                  /* the Mac said XOFF */
static volatile uint32_t mac_xoff_us;
#define XOFF_LIMIT_US   2000000u                                /* a lost XON must not stop the link for good */
volatile uint32_t wifi_link_uart_err;                           /* receive errors flagged by UART1 (overrun, framing, break) */
volatile uint32_t wifi_link_ppp_good, wifi_link_ppp_bad;        /* PPP frames handed to the Mac, by their FCS */

/* A pause after every complete PPP frame handed to the Mac. The emulated serial chip gives the Mac's interrupt routine the next byte the
 * moment it has read one (a real one at 57600 baud makes it wait 174 us), so two frames lying ready back to back were swallowed in a single
 * interrupt, MacPPP never got in between to empty the driver's buffer, and the second frame was lost: every time, with a TCP
 * retransmission wait of 1.4 s after it (packet trace on the ESP32, 2026-12-21). Pacing every byte instead costs an interrupt per byte and
 * was three times slower. 0 = no pause. Same article, 45 KB: 45.6 s without the pause (and 58 to 77 KB on the wire), 24.5 s with it. */
volatile uint32_t wifi_link_frame_gap_us = 40000;       /* 3, 8 and 20 ms still lost frames with the Mac's whole window on its way; 40 ms never did */
static uint32_t rx_frame_us;
static bool rx_frame_hold;

/* checks the PPP frames on their way to the Mac (debug): FCS-16 over the unescaped bytes between 0x7E flags */
static void __not_in_flash_func(ppp_watch)(uint8_t c)
{
        static uint16_t fcs = 0xffff;
        static uint32_t n;
        static bool esc;

        if (c == 0x7e) {
                if (n >= 4) {
                        if (fcs == 0xf0b8) wifi_link_ppp_good++; else wifi_link_ppp_bad++;
                        rx_frame_us = time_us_32();
                        rx_frame_hold = true;
                }
                fcs = 0xffff; n = 0; esc = false;
                return;
        }
        if (c == 0x7d) { esc = true; return; }
        if (esc) { c ^= 0x20; esc = false; }
        fcs ^= c;
        for (int i = 0; i < 8; i++)
                fcs = (fcs & 1) ? (fcs >> 1) ^ 0x8408 : fcs >> 1;
        n++;
}
volatile uint32_t wifi_link_rx_gap_us;                          /* bytes to the Mac at most one per this (0: as fast as it reads) */
static uint32_t rx_last_us;
volatile uint32_t wifi_link_frames;                             /* control frames received, for the debugger */
volatile uint32_t wifi_link_rx_max;                             /* deepest the receive ring has been: mouse frames wait behind that much modem data */

/* Bluetooth mouse (the ESP32 is its host, wifi_modem/idf/main/ble.cpp). Movement adds up here until the umac loop takes it. Button
 * changes queue and are let through one every BM_HOLD_US, so a click that arrives in one burst still lasts long enough for the Mac
 * to see it. */
#define BM_HOLD_US      40000u
static volatile int32_t bm_dx, bm_dy;
static volatile uint8_t bm_q[8], bm_qh, bm_qt, bm_last, bm_level;
volatile uint32_t wifi_link_mouse_frames;                       /* for the debugger */

static void __not_in_flash_func(bm_button)(uint8_t b)
{
        if (b != bm_last && (uint8_t)(bm_qh - bm_qt) < 8u) {
                bm_q[bm_qh++ & 7u] = b;
                bm_last = b;
        }
}

/* the umac loop (same core as the link's interrupt): raw counts in HID directions, button 0 / 1 */
void __not_in_flash_func(wifi_link_mouse_take)(int *dx, int *dy, int *button)
{
        static uint32_t changed_us;
        uint32_t s = save_and_disable_interrupts();

        *dx = bm_dx;
        *dy = bm_dy;
        bm_dx = bm_dy = 0;
        if (bm_qh != bm_qt && time_us_32() - changed_us >= BM_HOLD_US) {
                bm_level = bm_q[bm_qt++ & 7u];
                changed_us = time_us_32();
        }
        *button = bm_level;
        restore_interrupts(s);
}

/* For the menu bar (menubar_battery.c): the modem is asked how the Wi-Fi is every 5 s, as the Notebook
 * app does while it is open; an answer older than 20 s counts as none. */
static volatile uint32_t status_us;
static volatile bool status_seen;

void wifi_link_poll(void)               /* often, from the umac core */
{
        static uint32_t asked_us;
        static const uint8_t ask = 'S';
        uint32_t now = time_us_32();

        if (now - asked_us < 5000000u)
                return;
        asked_us = now;
        wifi_link_send(&ask, 1);
}

int wifi_link_bars(void)                /* any core: 0 = not connected (or no answer from the modem), 1..4 = signal */
{
        const struct wifi_link_state *w = &wifi_link_state;
        static int shown;
        int rssi = w->rssi, up, down;

        if (!status_seen || time_us_32() - status_us > 20000000u || w->status != 3u)
                return shown = 0;
        /* a reading wanders by a few dB: a bar comes or goes only 2 dB past its limit */
        up = rssi - 2 >= -55 ? 4 : rssi - 2 >= -65 ? 3 : rssi - 2 >= -75 ? 2 : 1;
        down = rssi + 2 >= -55 ? 4 : rssi + 2 >= -65 ? 3 : rssi + 2 >= -75 ? 2 : 1;
        if (up > shown)
                shown = up;
        else if (down < shown)
                shown = down;
        return shown;
}

static void __not_in_flash_func(ctl_frame)(const uint8_t *d, unsigned int n)
{
        struct wifi_link_state *w = &wifi_link_state;

        wifi_link_frames++;
        if (d[0] == 's' && n >= 8) {
                unsigned int l = d[7] > 32u ? 32u : d[7];
                if (8u + l > n)
                        return;
                w->status = d[1];
                w->rssi = (int8_t)d[2];
                memcpy(w->ip, d + 3, 4);
                w->ssid_len = (uint8_t)l;
                memcpy(w->ssid, d + 8, l);
                w->status_seq++;
                status_us = time_us_32();
                status_seen = true;
        } else if (d[0] == 'c' && n >= 3) {
                if (!d[2]) {
                        w->scan_count = 0;
                        w->scanning = 0;
                        return;
                }
                if (n < 6 || d[1] >= WIFI_LINK_NETS)
                        return;
                unsigned int l = d[5] > 32u ? 32u : d[5];
                if (6u + l > n)
                        return;
                w->net[d[1]].rssi = (int8_t)d[3];
                w->net[d[1]].open = d[4];
                w->net[d[1]].len = (uint8_t)l;
                memcpy(w->net[d[1]].ssid, d + 6, l);
                if (d[1] + 1u >= d[2] || d[1] + 1u >= WIFI_LINK_NETS) {
                        w->scan_count = d[2] > WIFI_LINK_NETS ? WIFI_LINK_NETS : d[2];
                        w->scanning = 0;
                }
        } else if (d[0] == 'm' && n >= 6) {
                bm_dx += (int16_t)(uint16_t)(d[2] | d[3] << 8);
                bm_dy += (int16_t)(uint16_t)(d[4] | d[5] << 8);
                bm_button(d[1] & 7u);        /* x86: the PC takes the right and middle button too (the Mac: & 1u) */
                wifi_link_mouse_frames++;
        } else if (d[0] == 'b' && n >= 5) {
                unsigned int l = d[4] > 32u ? 32u : d[4];
                if (5u + l > n)
                        return;
                w->bt_state = d[1];
                w->bt_why = d[2];
                w->bt_rssi = (int8_t)d[3];
                w->bt_name_len = (uint8_t)l;
                memcpy(w->bt_name, d + 5, l);
                w->bt_seq++;
                if (d[1] != 3)
                        bm_button(0);           /* the mouse went away with its button down */
        } else if (d[0] == 'd' && n >= 3) {
                if (!d[2]) {
                        w->bt_count = 0;
                        w->bt_scanning = 0;
                        return;
                }
                if (n < 6 || d[1] >= WIFI_LINK_BT_DEVS)
                        return;
                unsigned int l = d[5] > 32u ? 32u : d[5];
                if (6u + l > n)
                        return;
                w->bt_dev[d[1]].rssi = (int8_t)d[3];
                w->bt_dev[d[1]].kind = d[4];
                w->bt_dev[d[1]].len = (uint8_t)l;
                memcpy(w->bt_dev[d[1]].name, d + 6, l);
                if (d[1] + 1u >= d[2] || d[1] + 1u >= WIFI_LINK_BT_DEVS) {
                        w->bt_count = d[2] > WIFI_LINK_BT_DEVS ? WIFI_LINK_BT_DEVS : d[2];
                        w->bt_scanning = 0;
                }
        }
}

/* one byte from the ESP32: modem data into the ring (returns 1), or part of a control frame */
static int __not_in_flash_func(rx_byte)(uint8_t c)
{
        static unsigned int st, got, len;
        static uint8_t f[255];

        switch (st) {
        case 0:
                if (c == DLE) { st = 1; return 0; }
                break;
        case 1:
                if (c == STX) { st = 2; return 0; }
                st = 0;
                if (c != DLE)
                        return 0;
                break;
        case 2:
                len = c; got = 0; st = c ? 3 : 0;
                return 0;
        default:
                f[got++] = c;
                if (got == len) { ctl_frame(f, len); st = 0; }
                return 0;
        }
        if (c == 0x11 || c == 0x13)
                wifi_link_rx_xonxoff++;
        rxb[rxh++ % RXN] = c;
        if (rxh - rxt > wifi_link_rx_max)
                wifi_link_rx_max = rxh - rxt;
        return 1;
}

static void __not_in_flash_func(tx_fill)(void)
{
        uart_hw_t *u = uart_get_hw(uart1);

        while (txt != txh && !(u->fr & UART_UARTFR_TXFF_BITS))
#if SETUPAPP    /* x86: nothing stays in the ring: a password of the set-up program went through it */
        {
                u->dr = txb[txt % TXN];
                txb[txt++ % TXN] = 0;
        }
#else
                u->dr = txb[txt++ % TXN];
#endif
        if (txt != txh)
                hw_set_bits(&u->imsc, UART_UARTIMSC_TXIM_BITS);
        else
                hw_clear_bits(&u->imsc, UART_UARTIMSC_TXIM_BITS);
}

static void __not_in_flash_func(rx_drain)(void)
{
        uart_hw_t *u = uart_get_hw(uart1);

        while (!(u->fr & UART_UARTFR_RXFE_BITS)) {
                if (rxh - rxt >= RXN) {
                        hw_clear_bits(&u->imsc, UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS);
                        return;
                }
                uint32_t v = u->dr;
                if (v & 0xf00u)
                        wifi_link_uart_err++;
                wifi_link_rx_bytes += rx_byte((uint8_t)v);
        }
}

static void __not_in_flash_func(link_irq)(void)
{
        uart_hw_t *u = uart_get_hw(uart1);

        u->icr = UART_UARTICR_TXIC_BITS | UART_UARTICR_RTIC_BITS | UART_UARTICR_OEIC_BITS | UART_UARTICR_FEIC_BITS | UART_UARTICR_BEIC_BITS;
        rx_drain();
        tx_fill();
}

static int __not_in_flash_func(link_tx_space)(void)
{
        return txh - txt < TXN - 1u;            /* room for an escaped byte */
}

static void __not_in_flash_func(link_tx)(uint8_t d)
{
        uint32_t s = save_and_disable_interrupts();

        if (d == 0x11 || d == 0x13) {   /* flow control from the Mac's serial driver: act on it, do not send it on */
                wifi_link_xonxoff[d == 0x13]++;
                mac_xoff = d == 0x13;
                mac_xoff_us = time_us_32();
                restore_interrupts(s);
                return;
        }
        if (txh - txt < TXN - 1u) {
                txb[txh++ % TXN] = d;
                if (d == DLE)
                        txb[txh++ % TXN] = DLE;
                wifi_link_tx_bytes++;
        }
        tx_fill();
        restore_interrupts(s);
}

#if SETUPAPP    /* x86: requests that the ESP32 answers with one 's' frame each (setup.c) */
uint32_t wifi_link_asked;
#endif
bool wifi_link_send(const uint8_t *p, unsigned int n)
{
        uint32_t s;

        if (!n || n > 255u)
                return false;
        s = save_and_disable_interrupts();
        if (TXN - (txh - txt) < n + 3u) {
                restore_interrupts(s);
                return false;
        }
        txb[txh++ % TXN] = DLE;
        txb[txh++ % TXN] = STX;
        txb[txh++ % TXN] = (uint8_t)n;
        for (unsigned int i = 0; i < n; i++)
                txb[txh++ % TXN] = p[i];
#if SETUPAPP
        if (p[0] == 'S' || p[0] == 'J' || p[0] == 'F')
                wifi_link_asked++;
#endif
        tx_fill();
        restore_interrupts(s);
        return true;
}

static int __not_in_flash_func(link_rx_avail)(void)
{
        if (mac_xoff) {
                if (time_us_32() - mac_xoff_us < XOFF_LIMIT_US)
                        return 0;
                mac_xoff = false;
        }
        if (wifi_link_rx_gap_us && time_us_32() - rx_last_us < wifi_link_rx_gap_us)
                return 0;
        if (rx_frame_hold) {
                if (time_us_32() - rx_frame_us < wifi_link_frame_gap_us)
                        return 0;
                rx_frame_hold = false;
        }
        return rxh != rxt;
}

static uint8_t __not_in_flash_func(link_rx)(void)
{
        uint8_t d = rxb[rxt++ % RXN];

        rx_last_us = time_us_32();
        ppp_watch(d);

        if (rxh - rxt == RXN / 2) {             /* room again after a stop */
                uint32_t s = save_and_disable_interrupts();
                rx_drain();
                hw_set_bits(&uart_get_hw(uart1)->imsc, UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS);
                restore_interrupts(s);
        }
        return d;
}

void wifi_link_init(void)
{
        static const struct umac_serial s = { link_tx_space, link_tx, link_rx_avail, link_rx };

        gpio_put(GPIO_ESP_EN, 0);
        uart_init(uart1, LINK_BAUD);
        uart_set_format(uart1, 8, 1, UART_PARITY_NONE);
        gpio_set_function(GPIO_ESP_UART_TX, GPIO_FUNC_UART_AUX);
        gpio_set_function(GPIO_ESP_UART_RX, GPIO_FUNC_UART_AUX);
        gpio_pull_up(GPIO_ESP_UART_RX);
        gpio_set_function(GPIO_ESP_UART_CTS, GPIO_FUNC_UART);
        gpio_pull_down(GPIO_ESP_UART_CTS);      /* ESP32 off or booting: let bytes go, do not wedge the Mac's serial driver */
        gpio_set_function(GPIO_ESP_UART_RTS, GPIO_FUNC_UART);
        uart_set_hw_flow(uart1, true, true);
        uart_set_fifo_enabled(uart1, true);
        irq_set_exclusive_handler(UART1_IRQ, link_irq);
        irq_set_enabled(UART1_IRQ, true);
        hw_set_bits(&uart_get_hw(uart1)->imsc, UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS);
        umac_set_serial(&s);
        busy_wait_ms(2);
        gpio_put(GPIO_ESP_EN, 1);
}

#else
struct wifi_link_state wifi_link_state;
void wifi_link_init(void) {}
bool wifi_link_send(const uint8_t *p, unsigned int n) { (void)p; (void)n; return false; }
void wifi_link_mouse_take(int *dx, int *dy, int *button) { *dx = *dy = *button = 0; }
void wifi_link_poll(void) {}
int wifi_link_bars(void) { return -1; }
#endif
