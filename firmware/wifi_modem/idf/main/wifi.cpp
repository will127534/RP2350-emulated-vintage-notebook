#include "wifi.h"
#include <string.h>
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "freertos/semphr.h"

static esp_netif_t *sta;
static volatile int status = WL_DISCONNECTED;
static volatile bool wasUp, hold;               /* hold: we are leaving on purpose, do not reconnect */
static SemaphoreHandle_t lock;

static void onEvent(void *, esp_event_base_t base, int32_t id, void *data)
{
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    wifi_config_t c = {};
    if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0]) esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    auto *d = (wifi_event_sta_disconnected_t *)data;
    switch (d->reason) {
    case WIFI_REASON_NO_AP_FOUND: case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY: case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
      status = WL_NO_SSID_AVAIL; break;
    case WIFI_REASON_AUTH_FAIL: case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: case WIFI_REASON_HANDSHAKE_TIMEOUT: case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_AUTH_EXPIRE: case WIFI_REASON_CONNECTION_FAIL:
      status = WL_CONNECT_FAILED; break;
    default:
      status = wasUp ? WL_CONNECTION_LOST : WL_DISCONNECTED; break;
    }
    wasUp = false;
    if (!hold) esp_wifi_connect();              /* keep trying, as the Arduino build's auto-reconnect did */
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    status = WL_CONNECTED;
    wasUp = true;
  }
}

void wifi_start()
{
  lock = xSemaphoreCreateMutex();
  sta = esp_netif_create_default_wifi_sta();
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  esp_wifi_init(&cfg);
  esp_wifi_set_storage(WIFI_STORAGE_FLASH);     /* the saved network lives in NVS, as before */
  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, onEvent, nullptr);
  esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onEvent, nullptr);
  esp_wifi_set_mode(WIFI_MODE_STA);
  esp_wifi_set_ps(WIFI_PS_NONE);                /* ble.cpp changes this when Bluetooth starts */
  esp_wifi_start();
}

int wifi_status() { return status; }

Str wifi_ssid()
{
  wifi_ap_record_t a = {};
  if (status == WL_CONNECTED && esp_wifi_sta_get_ap_info(&a) == ESP_OK) return Str((const char *)a.ssid);
  wifi_config_t c = {};
  esp_wifi_get_config(WIFI_IF_STA, &c);
  return Str((const char *)c.sta.ssid);
}

int wifi_rssi()
{
  wifi_ap_record_t a = {};
  return status == WL_CONNECTED && esp_wifi_sta_get_ap_info(&a) == ESP_OK ? a.rssi : 0;
}

uint32_t wifi_ip()
{
  esp_netif_ip_info_t i = {};
  return status == WL_CONNECTED && esp_netif_get_ip_info(sta, &i) == ESP_OK ? i.ip.addr : 0;
}

uint32_t wifi_dns()
{
  esp_netif_dns_info_t d = {};
  return esp_netif_get_dns_info(sta, ESP_NETIF_DNS_MAIN, &d) == ESP_OK ? d.ip.u_addr.ip4.addr : 0;
}

void wifi_join(const char *ssid, const char *pass)
{
  xSemaphoreTake(lock, portMAX_DELAY);
  hold = true;
  esp_wifi_disconnect();
  wait_ms(100);
  wifi_config_t c = {};
  strlcpy((char *)c.sta.ssid, ssid, sizeof c.sta.ssid);
  if (pass) strlcpy((char *)c.sta.password, pass, sizeof c.sta.password);
  c.sta.threshold.authmode = WIFI_AUTH_OPEN;    /* any security the network offers */
  c.sta.pmf_cfg.capable = true;
  esp_wifi_set_config(WIFI_IF_STA, &c);
  memset(&c, 0, sizeof c);
  status = WL_DISCONNECTED;
  hold = false;
  esp_wifi_connect();
  xSemaphoreGive(lock);
}

void wifi_forget()
{
  xSemaphoreTake(lock, portMAX_DELAY);
  hold = true;
  esp_wifi_disconnect();
  wifi_config_t c = {};
  esp_wifi_set_config(WIFI_IF_STA, &c);
  status = WL_DISCONNECTED;
  xSemaphoreGive(lock);
}

int wifi_scan(WifiNet *out, int max)
{
  xSemaphoreTake(lock, portMAX_DELAY);
  bool up = status == WL_CONNECTED, was = hold;
  if (!up) { hold = true; esp_wifi_disconnect(); wait_ms(50); }  /* a station busy reconnecting refuses to scan */
  int m = 0;
  if (esp_wifi_scan_start(nullptr, true) == ESP_OK) {
    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    if (n > 40) n = 40;
    wifi_ap_record_t *r = (wifi_ap_record_t *)calloc(n ? n : 1, sizeof *r);
    if (r && esp_wifi_scan_get_ap_records(&n, r) == ESP_OK) {        /* comes sorted by signal */
      for (int i = 0; i < n && m < max; i++) {
        if (!r[i].ssid[0]) continue;
        bool dup = false;
        for (int j = 0; j < m && !dup; j++) dup = !strcmp(out[j].ssid, (const char *)r[i].ssid);
        if (dup) continue;
        strlcpy(out[m].ssid, (const char *)r[i].ssid, sizeof out[m].ssid);
        out[m].rssi = r[i].rssi;
        out[m].open = r[i].authmode == WIFI_AUTH_OPEN;
        m++;
      }
    }
    free(r);
  }
  if (!up) {
    hold = was;
    wifi_config_t c = {};
    if (!hold && esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0]) esp_wifi_connect();
  }
  xSemaphoreGive(lock);
  return m;
}
