/*
 * TLS carrier for the Mac.
 *
 * The Mac opens a TCP connection to <any host>:443 and talks in the clear, as it would on port 80. proxy.cpp steers that
 * connection to the listener here (as it steers port 80 to the web server) and remembers where it was meant to go; the DNS
 * relay has remembered the host's name. Here a TLS connection to that host is opened, the host's certificate is checked
 * against the built-in root bundle under that name, and bytes are passed both ways until one side closes.
 *
 * Nothing here knows what the bytes mean, and nothing is stored or logged but the host name, byte counts and times.
 *
 * A Mac program that does bring its own TLS is left alone: when the first byte from the Mac is a TLS handshake record
 * (0x16), the connection is passed to the host as it is, without a second layer.
 *
 * If the name is not known (the Mac connected to a bare address) or the certificate does not match, the connection to the
 * Mac is closed without a byte: the Mac program sees "closed, nothing received". The reason is in the log (10.0.5.1/log).
 */
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"
#include "lwip/ip4_addr.h"
#include "esp_tls.h"
#include "esp_crt_bundle.h"
#include "esp_system.h"
#include "proxy.h"
#include "tls.h"

#define MAC_IP          PP_HTONL(LWIP_MAKEU32(10, 0, 5, 2))
#define BUF             1024
#define IDLE_MS         120000u         /* nothing either way for this long: close */
#define FIRST_MS        15000u          /* the Mac must say something within this after connecting */
#define AT_ONCE         1               /* TLS sessions at a time: each takes about 40 KB of the heap while it is open */

static SemaphoreHandle_t slots;

static bool toMac(int fd, const uint8_t *b, int n)
{
  while (n > 0) {
    int k = send(fd, b, n, 0);          /* waits for room (the link to the Mac is slow); gives up after the send timeout */
    if (k <= 0) return false;
    b += k; n -= k;
  }
  return true;
}

static bool toHost(esp_tls_t *t, const uint8_t *b, int n)
{
  for (uint32_t t0 = ms_now(); n > 0;) {
    int k = esp_tls_conn_write(t, b, n);
    if (k > 0) { b += k; n -= k; t0 = ms_now(); continue; }
    if ((k != ESP_TLS_ERR_SSL_WANT_READ && k != ESP_TLS_ERR_SSL_WANT_WRITE) || ms_now() - t0 > 20000) return false;
    wait_ms(10);
  }
  return true;
}

static void nonBlocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

/* Mac <-> host through TLS. 'first' is what the Mac has already said. */
static void carry(int mac, esp_tls_t *tls, const uint8_t *first, int nfirst, unsigned *up, unsigned *down)
{
  int host = -1;
  esp_tls_get_conn_sockfd(tls, &host);
  if (host < 0) return;
  nonBlocking(host);
  uint8_t *b = (uint8_t *)malloc(BUF);
  if (!b) return;
  bool macDone = false;                 /* the Mac has closed its side; it may still be waiting for the answer */
  if (nfirst && !toHost(tls, first, nfirst)) { free(b); return; }
  *up += nfirst;
  for (uint32_t last = ms_now();;) {
    bool moved = false;
    int n = esp_tls_conn_read(tls, b, BUF);
    if (n > 0) { if (!toMac(mac, b, n)) break; *down += n; moved = true; }
    else if (n == 0) break;                                                     /* the host closed */
    else if (n != ESP_TLS_ERR_SSL_WANT_READ && n != ESP_TLS_ERR_SSL_WANT_WRITE) break;
    if (!macDone) {
      n = recv(mac, b, BUF, MSG_DONTWAIT);
      if (n > 0) { if (!toHost(tls, b, n)) break; *up += n; moved = true; }
      else if (n == 0) macDone = true;
      else if (errno != EAGAIN && errno != EWOULDBLOCK) break;
    }
    if (moved) { last = ms_now(); continue; }
    if (ms_now() - last > IDLE_MS) break;
    fd_set r;
    FD_ZERO(&r);
    FD_SET(host, &r);
    if (!macDone) FD_SET(mac, &r);
    struct timeval tv = { 0, 200000 };
    select((host > mac ? host : mac) + 1, &r, nullptr, nullptr, &tv);
  }
  free(b);
}

/* The Mac brought its own TLS: pass the connection on as it is. */
static void carryRaw(int mac, uint32_t ip, const uint8_t *first, int nfirst, unsigned *up, unsigned *down)
{
  int host = socket(AF_INET, SOCK_STREAM, 0);
  if (host < 0) return;
  struct sockaddr_in a = {};
  a.sin_family = AF_INET; a.sin_port = htons(443); a.sin_addr.s_addr = ip;
  struct timeval tv = { 20, 0 };
  setsockopt(host, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  uint8_t *b = (uint8_t *)malloc(BUF);
  if (b && connect(host, (struct sockaddr *)&a, sizeof a) == 0 && send(host, first, nfirst, 0) == nfirst) {
    *up += nfirst;
    bool macDone = false;
    for (uint32_t last = ms_now();;) {
      bool moved = false;
      int n = recv(host, b, BUF, MSG_DONTWAIT);
      if (n > 0) { if (!toMac(mac, b, n)) break; *down += n; moved = true; }
      else if (n == 0) break;
      else if (errno != EAGAIN && errno != EWOULDBLOCK) break;
      if (!macDone) {
        n = recv(mac, b, BUF, MSG_DONTWAIT);
        if (n > 0) { if (send(host, b, n, 0) != n) break; *up += n; moved = true; }
        else if (n == 0) { macDone = true; shutdown(host, SHUT_WR); }
        else if (errno != EAGAIN && errno != EWOULDBLOCK) break;
      }
      if (moved) { last = ms_now(); continue; }
      if (ms_now() - last > IDLE_MS) break;
      fd_set r;
      FD_ZERO(&r);
      FD_SET(host, &r);
      if (!macDone) FD_SET(mac, &r);
      struct timeval w = { 0, 200000 };
      select((host > mac ? host : mac) + 1, &r, nullptr, nullptr, &w);
    }
  }
  free(b);
  close(host);
}

static esp_tls_t *tlsOpen(const char *name)
{
  esp_tls_cfg_t cfg = {};
  cfg.crt_bundle_attach = esp_crt_bundle_attach;        /* the host must show a certificate for this name from a known root */
  cfg.timeout_ms = 20000;
  esp_tls_t *t = esp_tls_init();
  if (!t) return nullptr;
  if (esp_tls_conn_new_sync(name, strlen(name), 443, &cfg, t) != 1) { esp_tls_conn_destroy(t); return nullptr; }
  return t;
}

static void tlsConn(void *arg)          /* nothing with a destructor here: vTaskDelete() never returns */
{
  int mac = (int)(intptr_t)arg;
  struct sockaddr_in peer = {};
  socklen_t pl = sizeof peer;
  getpeername(mac, (struct sockaddr *)&peer, &pl);
  uint32_t ip = proxyOrigin(ntohs(peer.sin_port));
  char name[64] = "";
  proxyNameOf(ip, name, sizeof name);
  unsigned up = 0, down = 0;
  uint32_t t0 = ms_now();
  uint8_t first[256];
  int nfirst = 0;
  struct timeval tv = { FIRST_MS / 1000, 0 };
  setsockopt(mac, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  if (ip) nfirst = recv(mac, first, sizeof first, 0);
  tv.tv_sec = 30;
  setsockopt(mac, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  if (nfirst <= 0) note("tls %u: %s", ntohs(peer.sin_port), ip ? "the Mac said nothing" : "no destination");
  else if (first[0] == 0x16) { note("tls %u: own TLS, passed on", ntohs(peer.sin_port)); carryRaw(mac, ip, first, nfirst, &up, &down); }
  else if (!name[0]) note("tls %u: no name for %s, refused", ntohs(peer.sin_port), ipStr(ip).c_str());
  else if (xSemaphoreTake(slots, pdMS_TO_TICKS(30000)) != pdTRUE) note("tls %u: busy", ntohs(peer.sin_port));
  else {
    esp_tls_t *t = tlsOpen(name);
    if (!t) note("tls %u: %s refused or not trusted, free %u", ntohs(peer.sin_port), name, (unsigned)esp_get_free_heap_size());
    else {
      note("tls %u: %s open in %u ms, free %u", ntohs(peer.sin_port), name, (unsigned)(ms_now() - t0), (unsigned)esp_get_free_heap_size());
      carry(mac, t, first, nfirst, &up, &down);
      esp_tls_conn_destroy(t);
    }
    xSemaphoreGive(slots);
  }
  note("tls %u: end, %u up, %u down, %u ms, stack left %u", ntohs(peer.sin_port), up, down, (unsigned)(ms_now() - t0), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  shutdown(mac, SHUT_RDWR);
  close(mac);
  vTaskDelete(nullptr);
}

static void tlsTask(void *)
{
  slots = xSemaphoreCreateCounting(AT_ONCE, AT_ONCE);
  int srv = socket(AF_INET, SOCK_STREAM, 0), one = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  struct sockaddr_in me = {};
  me.sin_family = AF_INET; me.sin_port = htons(443); me.sin_addr.s_addr = INADDR_ANY;
  bind(srv, (struct sockaddr *)&me, sizeof me);
  listen(srv, 4);
  for (;;) {
    struct sockaddr_in peer = {};
    socklen_t pl = sizeof peer;
    int fd = accept(srv, (struct sockaddr *)&peer, &pl);
    if (fd < 0) { wait_ms(10); continue; }
    if (peer.sin_addr.s_addr != MAC_IP) { close(fd); continue; }       /* only the Mac, never the Wi-Fi side */
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    if (xTaskCreate(tlsConn, "tls", 10240, (void *)(intptr_t)fd, 5, nullptr) != pdPASS) close(fd);
  }
}

void tlsStart() { xTaskCreate(tlsTask, "tlsd", 3072, nullptr, 5, nullptr); }

/* Console test, without the Mac: the same TLS connection, one HEAD request, the first line of the answer. */
struct Probe { char host[64], path[64]; int ver; SemaphoreHandle_t done; };
static void probeTask(void *arg)
{
  Probe *p = (Probe *)arg;
  uint32_t t0 = ms_now(), f0 = esp_get_free_heap_size();
  esp_tls_t *t = tlsOpen(p->host);
  if (!t) printf("[tls] %s: refused or not trusted (%u ms, free %u)\n", p->host, (unsigned)(ms_now() - t0), (unsigned)esp_get_free_heap_size());
  else {
    uint32_t t1 = ms_now(), f1 = esp_get_free_heap_size();
    char q[224], a[200];
    int n = snprintf(q, sizeof q, "GET %s HTTP/1.%d\r\nHost: %s\r\nConnection: close\r\n\r\n", p->path, p->ver, p->host), got = 0;
    toHost(t, (const uint8_t *)q, n);
    for (uint32_t s = ms_now(); got < (int)sizeof a - 1 && ms_now() - s < 10000;) {
      int k = esp_tls_conn_read(t, a + got, sizeof a - 1 - got);
      if (k > 0) got += k; else if (k == 0 || (k != ESP_TLS_ERR_SSL_WANT_READ && k != ESP_TLS_ERR_SSL_WANT_WRITE)) break;
      if (memchr(a, '\n', got)) break;
    }
    a[got] = 0;
    if (char *e = strpbrk(a, "\r\n")) *e = 0;
    printf("[tls] %s: open in %u ms, answer '%s'; heap %u before, %u while open, lowest ever %u, stack left %u\n", p->host, (unsigned)(t1 - t0), a,
           (unsigned)f0, (unsigned)f1, (unsigned)esp_get_minimum_free_heap_size(), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    esp_tls_conn_destroy(t);
  }
  xSemaphoreGive(p->done);
  vTaskDelete(nullptr);
}

void tlsProbe(const char *line)          /* <host> [<path> [0|1]]: GET the path with HTTP/1.0 or 1.1 */
{
  static Probe p;
  p.host[0] = 0; strcpy(p.path, "/"); p.ver = 0;
  sscanf(line, "%63s %63s %d", p.host, p.path, &p.ver);
  if (!p.done) p.done = xSemaphoreCreateBinary();
  if (xTaskCreate(probeTask, "tlsp", 10240, &p, 5, nullptr) != pdPASS) { printf("[tls] no memory for the test\n"); return; }
  xSemaphoreTake(p.done, pdMS_TO_TICKS(40000));
}
