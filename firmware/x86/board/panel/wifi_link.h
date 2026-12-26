#ifndef WIFI_LINK_H
#define WIFI_LINK_H
#include <stdbool.h>
#include <stdint.h>
/* The Mac's modem port <-> ESP32-C3 (wifi_modem firmware) over UART1. Call once on the core that runs umac, before umac_init(). */
void wifi_link_init(void);

/* Control frames for the notebook's settings app (wifi_modem/idf/main/main.cpp lists them). Same core as umac. */
#ifndef WIFI_LINK_NETS                  /* x86: 40 with the set-up program (net/setup.c), as many as the modem sends */
#define WIFI_LINK_NETS  16
#endif
#define WIFI_LINK_BT_DEVS 8
struct wifi_link_state {
        volatile uint32_t status_seq;   /* counts status frames */
        uint8_t status;                 /* Arduino wl_status_t: 3 connected, 4 wrong password, 6 not connected, 1 not found */
        int8_t rssi;
        uint8_t ip[4];
        uint8_t ssid_len;
        char ssid[32];
        volatile uint8_t scanning;
        uint8_t scan_count;
        struct { int8_t rssi; uint8_t open, len; char ssid[32]; } net[WIFI_LINK_NETS];
        /* Bluetooth mouse (wifi_modem/idf/main/ble.h) */
        volatile uint32_t bt_seq;       /* counts Bluetooth status frames */
        uint8_t bt_state;               /* 0 none paired, 1 paired but not here, 2 connecting / pairing, 3 connected, 4 pairing failed */
        uint8_t bt_why;                 /* after 4: 1 no answer, 2 refused, 3 not a mouse, 4 the paired mouse has dropped our keys */
        int8_t bt_rssi;
        uint8_t bt_name_len;
        char bt_name[32];
        volatile uint8_t bt_scanning;
        uint8_t bt_count;
        struct { int8_t rssi; uint8_t kind, len; char name[32]; } bt_dev[WIFI_LINK_BT_DEVS];
};
extern struct wifi_link_state wifi_link_state;
bool wifi_link_send(const uint8_t *p, unsigned int n);
/* For the menu bar: wifi_link_poll() often from the umac core (asks the modem for its Wi-Fi status every 5 s);
 * wifi_link_bars() from any core: -1 no modem on this board, 0 not connected, 1..4 signal strength. */
void wifi_link_poll(void);
int wifi_link_bars(void);
/* Bluetooth mouse movement since the last call (raw counts, HID directions) and its button; call on the umac core */
void wifi_link_mouse_take(int *dx, int *dy, int *button);
#endif
