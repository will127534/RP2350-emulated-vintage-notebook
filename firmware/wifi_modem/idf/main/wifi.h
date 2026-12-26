#pragma once
/* The ESP32-C3's Wi-Fi station on ESP-IDF. Status numbers as the setup page, the RP2350 link and the Mac app know them. */
#include "net.h"

enum { WL_IDLE_STATUS = 0, WL_NO_SSID_AVAIL = 1, WL_SCAN_COMPLETED = 2, WL_CONNECTED = 3, WL_CONNECT_FAILED = 4, WL_CONNECTION_LOST = 5,
       WL_DISCONNECTED = 6 };

struct WifiNet { char ssid[33]; int8_t rssi; bool open; };

void wifi_start();                      /* after NVS, esp_netif and the event loop: joins the network saved last time, if any */
int wifi_status();
static inline bool wifi_connected() { return wifi_status() == WL_CONNECTED; }
Str wifi_ssid();
int wifi_rssi();
uint32_t wifi_ip();                     /* network order; 0 when not connected */
uint32_t wifi_dns();
void wifi_join(const char *ssid, const char *pass);     /* saved in the chip's NVS; returns at once, watch wifi_status() */
void wifi_forget();                     /* leave and forget the saved network */
int wifi_scan(WifiNet *out, int max);   /* blocking; names once each, strongest first */
