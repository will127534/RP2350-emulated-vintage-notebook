/* Wi-Fi "modem" for the notebook's ESP32-C3 (module U4).
 *
 * The emulated Mac's modem port reaches us over UART1 (460800 8N1, RTS/CTS). We answer like a Hayes modem; any ATD... command
 * says CONNECT and starts PPP. Behind PPP: NAT to the Wi-Fi network, a DNS relay, and a small web site at http://10.0.5.1/ where
 * the person at the Mac picks a network and types its password. The password goes from that form into wifi_join() and the
 * ESP32's own NVS; it is never printed or sent anywhere else. The site only answers the PPP side.
 *
 * Plain ESP-IDF (v5.5); it began as an Arduino sketch. net.h / wifi.h hold what the Arduino core used to provide.
 *
 * BENCH=1 serves the modem on UART0 (the debug port, 460800) instead, so a Mac emulated on a PC / Raspberry Pi can use it.
 *
 * Notebook link to the RP2350 (not BENCH): 0x10 is an escape. A modem byte 0x10 travels as 10 10; 10 02 <len> <payload> is a
 * control frame for the notebook's own settings app (Wi-Fi status, scan, join, forget), so it works while PPP is running.
 *
 * Bluetooth LE mouse (ble.cpp, not BENCH): paired from the settings app over the same control frames; its movement goes to the
 * RP2350 as 'm' frames. Console (UART0, 115200) for trying it without the Mac: bs = find, b? = show, bp <n> = pair, bf = forget,
 * mm <dx> <dy> <buttons> [times] = pretend mouse reports, mem = free memory, tw / td = record / print the TCP packets to and from the Mac,
 * tc [bytes] = show / set the window clamp.
 */
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include "net.h"
#include "wifi.h"
#include "nvs_flash.h"
#include "tls.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_sntp.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "driver/uart.h"
#include "lwip/tcpip.h"
#include "lwip/sockets.h"
#include "lwip/lwip_napt.h"
#include "lwip/dns.h"
#include "netif/ppp/pppapi.h"
#include "netif/ppp/pppos.h"
#include "proxy.h"
#include "image.h"
#include "ctl.h"
#include "ble.h"

#ifndef BENCH
#define BENCH 0
#endif
#if BENCH
static const uart_port_t MU = UART_NUM_0;
#define LOG(...) do {} while (0)
#else
static const uart_port_t MU = UART_NUM_1;
#define LOG(...) printf(__VA_ARGS__)
#endif
#define PIN_RX 6          /* <- RP2350 GPIO6 */
#define PIN_TX 7          /* -> RP2350 GPIO7 */
#define PIN_RTS 4         /* -> RP2350 GPIO22 (its CTS) */
#define PIN_CTS 5         /* <- RP2350 GPIO43 (its RTS) */
#define BAUD 460800

static const uint32_t MAC = PP_HTONL(LWIP_MAKEU32(10, 0, 5, 2));        /* the Mac, network order */

/* ---------------------------------------------------------------- link: modem bytes and control frames */
#define DLE 0x10
#define STX 0x02
#define MUX (!BENCH)

static int linkWrite(const void *d, size_t n)   /* modem bytes; each uart_write_bytes() call goes out whole */
{
#if MUX
  const uint8_t *p = (const uint8_t *)d;
  uint8_t b[260];
  size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    if (o > sizeof b - 2) { uart_write_bytes(MU, b, o); o = 0; }
    b[o++] = p[i];
    if (p[i] == DLE) b[o++] = DLE;
  }
  if (o) uart_write_bytes(MU, b, o);
  return n;
#else
  return uart_write_bytes(MU, d, n);
#endif
}

static void ctlSend(const uint8_t *p, size_t n)
{
#if MUX
  uint8_t b[3 + 255];
  if (n > 255) n = 255;
  b[0] = DLE; b[1] = STX; b[2] = n;
  memcpy(b + 3, p, n);
  uart_write_bytes(MU, b, n + 3);
#endif
}

static QueueHandle_t ctlQ;

/* split what came from the RP2350 into modem bytes (kept in b, count returned) and control frames (queued) */
static int linkRead(uint8_t *b, int k)
{
#if MUX
  static int st;                          /* 0 data, 1 after DLE, 2 length, 3 payload */
  static Ctl f;
  static int got;
  int o = 0;
  for (int i = 0; i < k; i++) {
    uint8_t c = b[i];
    switch (st) {
    case 0: if (c == DLE) st = 1; else b[o++] = c; break;
    case 1: if (c == DLE) { b[o++] = DLE; st = 0; } else if (c == STX) st = 2; else st = 0; break;
    case 2: f.n = c; got = 0; st = c ? 3 : 0; break;
    case 3: f.d[got++] = c; if (got == f.n) { xQueueSend(ctlQ, &f, 0); memset(&f, 0, sizeof f); st = 0; } break;
    }
  }
  return o;
#else
  return k;
#endif
}

/* ---------------------------------------------------------------- PPP */
static ppp_pcb *ppp;
static struct netif pppif;
static volatile enum { CMD, PPP_RUN, PPP_DEAD } mode = CMD;
static volatile bool pppUp;
static uint32_t rxBytes, txBytes;

static u32_t pppOut(ppp_pcb *, const void *d, u32_t n, void *) { txBytes += n; return linkWrite(d, n); }

static void pppStatus(ppp_pcb *, int err, void *)
{
  if (err == PPPERR_NONE) {
    pppUp = true;
    ip_napt_enable_netif(&pppif, 1);
    LOG("[ppp] up, Mac is %s\n", ip4addr_ntoa(netif_ip4_gw(&pppif)));
  } else {
    pppUp = false;
    mode = PPP_DEAD;
    LOG("[ppp] down, code %d\n", err);
  }
}

static bool resume;
static err_t pppSetup(struct tcpip_api_call_data *)
{
  ip4_addr_t a, b;
  if (!ppp) ppp = pppos_create(&pppif, pppOut, pppStatus, nullptr);
  if (!ppp) return ERR_MEM;
  proxyStart(&pppif);
  IP4_ADDR(&a, 10, 0, 5, 1);
  IP4_ADDR(&b, 10, 0, 5, 2);
  ppp_set_ipcp_ouraddr(ppp, &a);
  ppp_set_ipcp_hisaddr(ppp, &b);
  ppp->ipcp_wantoptions.accept_local = 0;
  ppp->ipcp_wantoptions.accept_remote = 0;
  ppp->ipcp_wantoptions.neg_vj = 0;       /* the link is fast; keep it simple for MacPPP */
  ppp->ipcp_allowoptions.neg_vj = 0;
  /* XON / XOFF (0x11 / 0x13) escaped both ways. The Mac's serial driver obeys a raw 0x13 from us: it stops sending, our acknowledgements
   * with it, until a 0x11 comes, and our sends then wait for ever (the modem's own test card stalled every time, 2026-12-20). And the Mac
   * escapes them in its frames, so a raw one from it is its driver's flow control (pico-mac src/wifi_link.c). */
  ppp->lcp_wantoptions.neg_asyncmap = 1;
  ppp->lcp_wantoptions.asyncmap = 0x000A0000;
  ppp->lcp_allowoptions.neg_asyncmap = 1;
  ppp->lcp_allowoptions.asyncmap = 0x000A0000;    /* lwIP asks the Mac to take these bits into the map it wants from us */
  ppp_set_silent(ppp, !resume);           /* dialled: let the Mac speak first: it misses a request sent right after CONNECT */
  return ppp_connect(ppp, 0);
}

static void reply(const char *s) { linkWrite(s, strlen(s)); }

static bool echoOn = true, quiet, verbose = true;

static void result(const char *text, int code)
{
  if (quiet) return;
  char b[48];
  if (verbose) snprintf(b, sizeof b, "\r\n%s\r\n", text);
  else snprintf(b, sizeof b, "%d\r", code);
  reply(b);
}

static void dial()
{
  struct tcpip_api_call_data c;
  result("CONNECT 57600", 1);
  uart_wait_tx_done(MU, pdMS_TO_TICKS(200));
  rxBytes = txBytes = 0;
  mode = PPP_RUN;
  if (tcpip_api_call(pppSetup, &c) != ERR_OK) { mode = CMD; result("NO CARRIER", 3); }
  LOG("[modem] dialled\n");
}

static void command(char *s)
{
  for (char *p = s; *p; p++) *p = toupper(*p);
  if (strncmp(s, "AT", 2)) return;
  s += 2;
  LOG("[modem] AT%s\n", s);
  while (*s) {
    switch (*s++) {
    case 'D': dial(); return;
    case 'E': echoOn = *s != '0'; if (isdigit(*s)) s++; break;
    case 'Q': quiet = *s == '1'; if (isdigit(*s)) s++; break;
    case 'V': verbose = *s != '0'; if (isdigit(*s)) s++; break;
    case 'Z': echoOn = verbose = true; quiet = false; if (isdigit(*s)) s++; break;
    case 'I': {
      char b[120];
      snprintf(b, sizeof b, "\r\nNotebook Wi-Fi modem, Wi-Fi %s, %s", wifi_connected() ? "connected" : "not connected", ipStr(wifi_ip()).c_str());
      reply(b);
      if (isdigit(*s)) s++;
      break; }
    case 'S': while (isdigit(*s) || *s == '=' || *s == '?') s++; break;
    case '&': case '\\': case '%': if (*s) s++; while (isdigit(*s)) s++; break;
    default: while (isdigit(*s)) s++; break;       /* H, M, L, X, ...: accepted, nothing to do */
    }
  }
  result("OK", 0);
}

static void modemTask(void *)
{
  static uint8_t b[1024];
  static char line[128];
  size_t n = 0;
  uint32_t lastRx = 0;
  int at = 0;
  for (;;) {
    int k = uart_read_bytes(MU, b, 1, pdMS_TO_TICKS(50));
    if (mode == PPP_DEAD) { mode = CMD; n = 0; result("NO CARRIER", 3); }
    if (k <= 0) continue;
    size_t more = 0;
    uart_get_buffered_data_len(MU, &more);
    if (more > sizeof b - 1) more = sizeof b - 1;
    if (more) k += uart_read_bytes(MU, b + 1, more, 0);
    k = linkRead(b, k);
    if (k <= 0) continue;
    rxBytes += k;
    if (mode == PPP_RUN) {
      /* "AT" at the start of a burst after a quiet second, outside any frame: the Mac restarted and is dialling again */
      if (ms_now() - lastRx > 1000 && k >= 2 && (b[0] & 0x5f) == 'A' && (b[1] & 0x5f) == 'T') at = 1;
      lastRx = ms_now();
      if (!at) { pppos_input_tcpip(ppp, b, k); continue; }
      at = 0;
      pppapi_close(ppp, 1);
      for (int i = 0; i < 40 && mode != PPP_DEAD; i++) wait_ms(10);
      mode = CMD; n = 0;
    }
    lastRx = ms_now();
    /* The Mac sends network packets but there is no call: this chip restarted. Start PPP from our side; the Mac's end is still
     * open and negotiates again. (Hanging up does not help: MacPPP stays closed then.) */
    if (!n && b[0] == 0x7e) {
      struct tcpip_api_call_data c;
      note("packets without a call: starting PPP again");
      mode = PPP_RUN;
      resume = true;
      if (tcpip_api_call(pppSetup, &c) != ERR_OK) mode = CMD;
      resume = false;
      continue;
    }
    for (int i = 0; i < k; i++) {
      char c = b[i] & 0x7f;
      if (echoOn) linkWrite(&c, 1);
      if (c == '\r') { line[n] = 0; n = 0; command(line); if (mode != CMD) break; }
      else if (c == 8 || c == 127) { if (n) n--; }
      else if (c >= ' ' && n < sizeof line - 1) line[n++] = c;
    }
  }
}

/* ---------------------------------------------------------------- DNS relay: 10.0.5.1:53 -> the network's own server */
static int dnsHome(uint8_t *q, int n)      /* answer with our own address */
{
  if (n < 17) return 0;
  int p = 12;
  while (p < n && q[p]) p += q[p] + 1;
  p += 5;
  if (p > n) return 0;
  q[2] = 0x85; q[3] = 0x80; q[6] = 0; q[7] = 1; q[8] = q[9] = q[10] = q[11] = 0;
  const uint8_t a[] = { 0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 5, 0, 4, 10, 0, 5, 1 };
  memcpy(q + p, a, sizeof a);
  return p + sizeof a;
}

static bool dnsIs(const uint8_t *q, int n, const char *wire)      /* wire = name in DNS form, e.g. "\4wifi" */
{
  int l = strlen(wire);
  if (n < 12 + l) return false;
  for (int i = 0; i < l; i++) if (tolower(q[12 + i]) != wire[i]) return false;
  return true;
}

/* remember which name an address was asked for: old browsers may not send a Host line */
static void dnsLearn(const uint8_t *q, int n)
{
  char name[64];
  int p = 12, o = 0;
  while (p < n && q[p] && q[p] < 64) {
    if (o + q[p] + 1 >= (int)sizeof name || p + q[p] >= n) return;
    if (o) name[o++] = '.';
    memcpy(name + o, q + p + 1, q[p]); o += q[p]; p += q[p] + 1;
  }
  name[o] = 0;
  p += 5;
  for (int k = q[6] << 8 | q[7]; k > 0 && p + 12 <= n; k--) {
    while (p < n && q[p] && q[p] < 0xc0) p += q[p] + 1;
    p += p < n && q[p] >= 0xc0 ? 2 : 1;
    if (p + 10 > n) return;
    int ty = q[p] << 8 | q[p + 1], l = q[p + 8] << 8 | q[p + 9];
    p += 10;
    if (ty == 1 && l == 4 && p + 4 <= n) { uint32_t ip; memcpy(&ip, q + p, 4); proxyName(ip, name); }
    p += l;
  }
}

static void dnsTask(void *)
{
  int s = socket(AF_INET, SOCK_DGRAM, 0), u = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in me = {}, from = {}, up = {};
  me.sin_family = AF_INET; me.sin_port = htons(53); me.sin_addr.s_addr = INADDR_ANY;
  bind(s, (struct sockaddr *)&me, sizeof me);
  struct timeval tv = { 0, 700000 };
  setsockopt(u, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  static uint8_t b[600];
  static struct { uint32_t t; int qn, rn; uint8_t q[80], r[320]; } mem[6];        /* old browsers ask again for every picture */
  int next = 0;
  for (;;) {
    socklen_t l = sizeof from;
    int n = recvfrom(s, b, sizeof b - 32, 0, (struct sockaddr *)&from, &l);
    if (n < 12 || from.sin_addr.s_addr != MAC) continue;
    if (!wifi_connected() || dnsIs(b, n, "\4wifi") || dnsIs(b, n, "\6galaxy\5einet\3net") /* MacWeb's home page, gone since the 1990s */) n = dnsHome(b, n);
    else {
      uint16_t id = b[0] | b[1] << 8;
      int qn = n - 12, hit = -1;
      uint8_t q[80];
      if (qn <= (int)sizeof q) {
        memcpy(q, b + 12, qn);
        for (int i = 0; i < 6; i++) if (mem[i].qn == qn && !memcmp(mem[i].q, q, qn) && ms_now() - mem[i].t < 300000) hit = i;
      }
      if (hit >= 0) {
        n = mem[hit].rn;
        memcpy(b, mem[hit].r, n);
        b[0] = id & 255; b[1] = id >> 8;
        sendto(s, b, n, 0, (struct sockaddr *)&from, sizeof from);
        continue;
      }
      static uint8_t ask[600];
      int an = n;
      memcpy(ask, b, n);
      up.sin_family = AF_INET; up.sin_port = htons(53); up.sin_addr.s_addr = wifi_dns();
      for (int k = 0; k < 4; k++) {             /* a lost packet must not cost the page */
        sendto(u, ask, an, 0, (struct sockaddr *)&up, sizeof up);
        do n = recv(u, b, sizeof b, 0); while (n > 1 && (b[0] | b[1] << 8) != id);
        if (n > 0) break;
        note("name lookup: no answer, try %d", k + 1);
      }
      if (n > 12 && n <= (int)sizeof mem[0].r && qn <= (int)sizeof q && !(b[3] & 15) && b[7]) {
        auto &m = mem[next];
        next = (next + 1) % 6;
        m.t = ms_now(); m.qn = qn; m.rn = n;
        memcpy(m.q, q, qn); memcpy(m.r, b, n);
      }
    }
    if (n > 0) { dnsLearn(b, n); sendto(s, b, n, 0, (struct sockaddr *)&from, sizeof from); }
  }
}

/* ---------------------------------------------------------------- setup site, HTML 2.0 for MacWeb */
static Str esc(const Str &s)
{
  Str o;
  for (char c : s) {
    if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '&') o += "&amp;"; else if (c == '"') o += "&quot;"; else o += c;
  }
  return o;
}

static Str field(const Str &body, const char *name)
{
  Str k = Str(name) + "=";
  int i = body.startsWith(k) ? 0 : body.indexOf("&" + k);
  if (i < 0) return "";
  i = body.indexOf('=', i) + 1;
  int e = body.indexOf('&', i);
  Str v = e < 0 ? body.substring(i) : body.substring(i, e), o;
  for (unsigned j = 0; j < v.length(); j++) {
    if (v[j] == '+') o += ' ';
    else if (v[j] == '%' && j + 2 < v.length()) { o += (char)strtol(v.substring(j + 1, j + 3).c_str(), nullptr, 16); j += 2; }
    else o += v[j];
  }
  return o;
}

static const char *why[] = { "idle", "that network was not found", "scan done", "connected", "could not join: check the password", "connection lost", "not connected" };

static Str statusHtml()
{
  int st = wifi_status();
  if (st == WL_CONNECTED)
    return "<P>Connected to <B>" + esc(wifi_ssid()) + "</B><BR>Address " + ipStr(wifi_ip()) + ", signal " + wifi_rssi() + " dBm</P>";
  return Str("<P>Wi-Fi: ") + (st <= WL_DISCONNECTED ? why[st] : "off") + "</P>";
}

static void page(Conn &c, const Str &title, const Str &body)
{
  Str h = "<HTML><HEAD><TITLE>" + title + "</TITLE></HEAD><BODY><H2>" + title + "</H2>" + body + "</BODY></HTML>\r\n";
  c.printf("HTTP/1.0 200 OK\r\nContent-Type: text/html\r\nContent-Length: %u\r\nPragma: no-cache\r\nConnection: close\r\n\r\n", h.length());
  c.print(h);
}

static void home(Conn &c)
{
  bool on = wifi_connected();
  Str b = statusHtml() + "<P><A HREF=\"http://10.0.5.1/scan\">Choose a network...</A></P>"
       "<P><A HREF=\"http://10.0.5.1/\">Check again</A>" + (on ? " | <A HREF=\"http://10.0.5.1/forget\">Forget this network</A>" : "") + "</P><HR>";
  if (on)
    b += "<P>Sites that suit this Mac:</P><UL><LI><A HREF=\"http://frogfind.com/\">FrogFind</A>, a search engine for old computers"
         "<LI><A HREF=\"http://68k.news/\">68k.news</A>, headlines"
         "<LI><A HREF=\"http://example.com/\">example.com</A>, a small test page</UL>"
         "<P>This page is always at http://10.0.5.1/</P>";
  page(c, "Wi-Fi", b);
}

static void scan(Conn &c)
{
  static WifiNet nets[40];
  int n = wifi_scan(nets, 40);
  Str b = "<FORM METHOD=\"POST\" ACTION=\"http://10.0.5.1/join\"><P>Network: <SELECT NAME=\"s\">";
  for (int i = 0; i < n; i++) b += "<OPTION>" + esc(Str(nets[i].ssid)) + "\n";
  b += "</SELECT></P><P>Password: <INPUT TYPE=\"password\" NAME=\"p\" SIZE=\"24\"></P><P><INPUT TYPE=\"submit\" VALUE=\"Join\"></P></FORM>"
       "<P><A HREF=\"http://10.0.5.1/scan\">Scan again</A> | <A HREF=\"http://10.0.5.1/\">Back</A></P>";
  page(c, "Choose a network", b);
}

static void join(Conn &c, const Str &body)
{
  Str s = field(body, "s"), p = field(body, "p");
  s.trim();
  if (!s.length()) { scan(c); return; }
  wifi_join(s.c_str(), p.length() ? p.c_str() : nullptr);
  wait_ms(300);
  for (int i = 0; i < 150; i++) {
    int st = wifi_status();
    if (st == WL_CONNECTED || st == WL_CONNECT_FAILED || (st == WL_NO_SSID_AVAIL && i > 60)) break;
    wait_ms(100);
  }
  LOG("[wifi] join: %s\n", wifi_connected() ? "connected" : "failed");
  page(c, wifi_connected() ? "You are on line" : "Not joined", statusHtml() + "<P><A HREF=\"http://10.0.5.1/scan\">Choose a network...</A> | <A HREF=\"http://10.0.5.1/\">Wi-Fi status</A></P>");
}

static void test(Conn &c)          /* /test: does this browser draw what we send? */
{
  page(c, "Picture test", "<P>A grey test card, 200 x 120:</P><P><IMG SRC=\"http://10.0.5.1/card.xbm\"></P><P>Text after it.</P>");
}

static SemaphoreHandle_t slots;

static void answer(Conn &c)
{
  uint32_t org = proxyOrigin(c.remotePort());
  c.setTimeout(8000);
  Str req = c.readStringUntil('\n'), l, hd;
  int len = 0;
  req.trim();
  do {
    l = c.readStringUntil('\n');
    l.trim();
    if (l.length() > 15 && l.substring(0, 15).equalsIgnoreCase("content-length:")) len = l.substring(15).toInt();
    if (l.length()) hd += l + "\n";
  } while (l.length() && hd.length() < 6000);
  if (org && wifi_connected() && req.length()) proxyServe(c, org, req, hd, len);
  else {
    Str body;
    for (uint32_t t0 = ms_now(); (int)body.length() < len && len < 1000 && ms_now() - t0 < 5000;) {
      int ch = c.read();
      if (ch >= 0) body += (char)ch; else wait_ms(1);
    }
    LOG("[web] %s\n", req.substring(0, 60).c_str());
    if (req.startsWith("GET /scan")) scan(c);
    else if (req.startsWith("GET /test")) test(c);
    else if (req.startsWith("GET /log")) { c.print("HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\n"); noteDump(c); }
    else if (req.startsWith("GET /card")) testCard(c, 200, 120);
    else if (req.startsWith("POST /join")) join(c, body);
    else if (req.startsWith("GET /forget")) { wifi_forget(); home(c); }
    else home(c);
  }
  c.flush();
  wait_ms(50);
  c.stop();
}

static void webConn(void *arg)          /* nothing with a destructor here: vTaskDelete() never returns, so it would leak */
{
  answer(*(Conn *)arg);
  delete (Conn *)arg;
  note("end, stack left %u", (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  xSemaphoreGive(slots);
  vTaskDelete(nullptr);
}

static void webTask(void *)
{
  slots = xSemaphoreCreateCounting(4, 4);
  int srv = socket(AF_INET, SOCK_STREAM, 0), one = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  struct sockaddr_in me = {};
  me.sin_family = AF_INET; me.sin_port = htons(80); me.sin_addr.s_addr = INADDR_ANY;
  bind(srv, (struct sockaddr *)&me, sizeof me);
  listen(srv, 8);
  for (;;) {
    int fd = accept(srv, nullptr, nullptr);
    if (fd < 0) { wait_ms(10); continue; }
    Conn *p = new Conn(fd);
    if (p->remoteIP() != MAC) { delete p; continue; }  /* only the Mac, never the Wi-Fi side */
    p->setNoDelay(true);        /* else every small piece waits for MacTCP's late acknowledgement of the one before */
    note("accept %u, free %u", p->remotePort(), (unsigned)esp_get_free_heap_size());
    xSemaphoreTake(slots, portMAX_DELAY);
    if (xTaskCreate(webConn, "conn", 9216, p, 5, nullptr) != pdPASS) { delete p; xSemaphoreGive(slots); }
  }
}

/* ---------------------------------------------------------------- control frames from the settings app (through the RP2350)
 * in:  'S' status | 'C' scan | 'J' <len> ssid <len> password | 'F' forget
 * out: 's' <wl_status_t> <rssi> <ip 4> <len> ssid | 'c' <index> <count> <rssi> <open 0/1> <len> ssid (count 0: none found)
 * The password goes to wifi_join() and the ESP32's NVS only, as from the setup page. */
static void ctlStatus()
{
  uint8_t b[40];
  Str ss = wifi_connected() ? wifi_ssid() : Str();
  uint32_t ip = wifi_connected() ? (uint32_t)wifi_ip() : 0;
  int l = ss.length() > 32 ? 32 : ss.length();
  b[0] = 's'; b[1] = wifi_status(); b[2] = (uint8_t)(int8_t)(wifi_connected() ? wifi_rssi() : 0);
  memcpy(b + 3, &ip, 4);
  b[7] = l;
  memcpy(b + 8, ss.c_str(), l);
  ctlSend(b, 8 + l);
}

static void ctlScan()
{
  static WifiNet nets[40];
  int m = wifi_scan(nets, 40);
  if (!m) { uint8_t b[3] = { 'c', 0, 0 }; ctlSend(b, 3); }
  for (int j = 0; j < m; j++) {
    uint8_t b[40];
    int l = strlen(nets[j].ssid);
    b[0] = 'c'; b[1] = j; b[2] = m; b[3] = (uint8_t)nets[j].rssi; b[4] = nets[j].open;
    b[5] = l;
    memcpy(b + 6, nets[j].ssid, l);
    ctlSend(b, 6 + l);
  }
}

static void ctlJoin(const Ctl &f)
{
  char ss[33] = {}, pw[65] = {};
  int a = f.n > 1 ? f.d[1] : 0;
  if (a < 1 || a > 32 || 2 + a >= f.n) return;
  memcpy(ss, f.d + 2, a);
  int b = f.d[2 + a];
  if (b > 64 || 3 + a + b > f.n) return;
  memcpy(pw, f.d + 3 + a, b);
  wifi_join(ss, b ? pw : nullptr);
  memset(pw, 0, sizeof pw);
  wait_ms(300);
  for (int i = 0; i < 150; i++) {
    int st = wifi_status();
    if (st == WL_CONNECTED || st == WL_CONNECT_FAILED || (st == WL_NO_SSID_AVAIL && i > 60)) break;
    wait_ms(100);
  }
  LOG("[wifi] join from the app: %s\n", wifi_connected() ? "connected" : "failed");
}

/* ---------------------------------------------------------------- Bluetooth mouse
 * in:  'B' 's' status | 'B' 'c' look for mice in pairing mode (about 6 s) | 'B' 'p' <index in the list> pair | 'B' 'f' forget
 * out: 'b' <state> <why> <rssi> <len> name   (ble.h BT_...; sent on request and whenever the state moves)
 *      'd' <index> <count> <rssi> <kind> <len> name   (count 0: none found)
 *      'm' <buttons> <dx lo> <dx hi> <dy lo> <dy hi>   (HID directions; bit 0 of buttons = left)
 * Movement waits in a short queue: reports with the same buttons add up while the link is busy, a change of buttons always gets
 * its own frame, so a quick click is never lost. */
static void btStatus()
{
  uint8_t b[40];
  BleStatus s;
  ble_status(&s);
  int l = strlen(s.name);
  b[0] = 'b'; b[1] = s.state; b[2] = s.why; b[3] = (uint8_t)s.rssi; b[4] = l;
  memcpy(b + 5, s.name, l);
  ctlSend(b, 5 + l);
}

static void btFound()
{
  static BleDev v[8];
  int m = ble_found(v, 8);
  LOG("[bt] %d in pairing mode\n", m);
  if (!m) { uint8_t b[3] = { 'd', 0, 0 }; ctlSend(b, 3); }
  for (int j = 0; j < m; j++) {
    uint8_t b[40];
    int l = strlen(v[j].name);
    LOG("[bt]   %d: %s, %d dBm%s\n", j, v[j].name, v[j].rssi, v[j].kind == 1 ? ", mouse" : "");
    b[0] = 'd'; b[1] = j; b[2] = m; b[3] = (uint8_t)v[j].rssi; b[4] = v[j].kind; b[5] = l;
    memcpy(b + 6, v[j].name, l);
    ctlSend(b, 6 + l);
  }
}

static void btTell(char what)            /* from the Bluetooth tasks: let ctlTask do the sending */
{
  static Ctl f;
  f.n = 2; f.d[0] = 'B'; f.d[1] = what;
  xQueueSend(ctlQ, &f, 0);
}
static void btChanged() { btTell('s'); }
static void btScanDone() { btTell('r'); }

static struct { uint8_t b; int16_t dx, dy; } mq[16];
static unsigned mqh, mqt;
static portMUX_TYPE mqLock = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t mouseH;
static inline int16_t clip16(int v) { return v > 32767 ? 32767 : v < -32767 ? -32767 : v; }

static void mouseTask(void *);

static void mouseIn(int b, int dx, int dy)       /* Bluetooth host task */
{
  if (!mouseH) xTaskCreate(mouseTask, "mouse", 2560, nullptr, 11, &mouseH);     /* with the first report: no mouse, no task */
  portENTER_CRITICAL(&mqLock);
  auto *l = mqh != mqt ? &mq[(mqh - 1) & 15] : nullptr;
  if (l && (l->b == (uint8_t)b || mqh - mqt >= 16)) { l->b = b; l->dx = clip16(l->dx + dx); l->dy = clip16(l->dy + dy); }
  else { mq[mqh & 15] = { (uint8_t)b, clip16(dx), clip16(dy) }; mqh++; }
  portEXIT_CRITICAL(&mqLock);
  if (mouseH) xTaskNotifyGive(mouseH);
}

static void mouseTask(void *)
{
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
    for (;;) {
      size_t room = 0;
      uart_get_tx_buffer_free_size(MU, &room);
      if (room < 16) { wait_ms(2); continue; }  /* the link is full: wait, the movement adds up meanwhile */
      portENTER_CRITICAL(&mqLock);
      bool any = mqh != mqt;
      auto e = mq[mqt & 15];
      if (any) mqt++;
      portEXIT_CRITICAL(&mqLock);
      if (!any) break;
      uint8_t f[6] = { 'm', e.b, (uint8_t)e.dx, (uint8_t)(e.dx >> 8), (uint8_t)e.dy, (uint8_t)(e.dy >> 8) };
      ctlSend(f, 6);
    }
  }
}

static void ctlTask(void *)
{
  static Ctl f;
  for (;;) {
    if (xQueueReceive(ctlQ, &f, portMAX_DELAY) != pdTRUE || !f.n) continue;
    switch (f.d[0]) {
    case 'S': ctlStatus(); break;
    case 'C': ctlScan(); break;
    case 'J': ctlJoin(f); ctlStatus(); break;
    case 'F': wifi_forget(); wait_ms(200); ctlStatus(); break;
    case 'B':
      switch (f.n > 1 ? f.d[1] : 0) {
      case 's': btStatus(); break;
      case 'c': ble_scan(); break;
      case 'r': btFound(); break;
      case 'p': if (f.n > 2) ble_pair(f.d[2]); break;
      case 'f': ble_forget(); break;
      }
      break;
    }
    memset(&f, 0, sizeof f);
  }
}

#if !BENCH
static void consoleTask(void *)         /* a few commands on the debug port, for trying Bluetooth without the Mac */
{
  char l[32];
  int n = 0;
  uart_driver_install(UART_NUM_0, 256, 0, 0, nullptr, 0);
  for (;;) {
    uint8_t c;
    if (uart_read_bytes(UART_NUM_0, &c, 1, portMAX_DELAY) != 1) continue;
    if (c != '\r' && c != '\n') { if (n < (int)sizeof l - 1) l[n++] = c; continue; }
    l[n] = 0;
    n = 0;
    if (!strcmp(l, "bs")) ble_scan();
    else if (!strcmp(l, "b?")) { ble_dump(); btFound(); }
    else if (!strncmp(l, "bp", 2)) ble_pair(atoi(l + 2));
    else if (!strcmp(l, "bf")) ble_forget();
    else if (!strncmp(l, "tp ", 3)) tlsProbe(l + 3);         /* tp <host>: TLS test without the Mac */
    else if (!strcmp(l, "w?")) printf("[wifi] status %d, '%s', %s, %d dBm\n", wifi_status(), wifi_ssid().c_str(), ipStr(wifi_ip()).c_str(), wifi_connected() ? wifi_rssi() : 0);
    else if (!strcmp(l, "tw")) { traceStart(); printf("[tcp] recording\n"); }
    else if (!strcmp(l, "td")) traceDump();
    else if (!strncmp(l, "tc", 2)) { if (l[2]) macWindow = atoi(l + 2); printf("[tcp] window towards the Mac at most %u bytes (0 = what it offers), %u packets changed\n", (unsigned)macWindow, (unsigned)wndClamped); }
    else if (!strncmp(l, "mm ", 3)) {            /* mm <dx> <dy> <buttons> [times]: pretend mouse reports, one every 8 ms */
      int dx = 0, dy = 0, b = 0, k = 1;
      sscanf(l + 3, "%d %d %d %d", &dx, &dy, &b, &k);
      for (int i = 0; i < k; i++) { mouseIn(b, dx, dy); wait_ms(8); }
      printf("[mouse] %d pretend reports sent\n", k);
    }
    else if (!strcmp(l, "mem")) {
      printf("[mem] free %u, lowest %u, biggest block %u\n", (unsigned)esp_get_free_heap_size(), (unsigned)esp_get_minimum_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT));
      printf("[mem] stack left: console %u, mouse %u", (unsigned)uxTaskGetStackHighWaterMark(nullptr), mouseH ? (unsigned)uxTaskGetStackHighWaterMark(mouseH) : 0);
      ble_stacks();
    }
  }
}
#endif

/* ---------------------------------------------------------------- */
extern "C" void app_main(void)
{
  /* never erase NVS here: it holds the network the person saved */
  setvbuf(stdout, nullptr, _IONBF, 0);  /* every line to the console at once */
  esp_err_t e = nvs_flash_init();
  if (e != ESP_OK) printf("[modem] NVS: %s\n", esp_err_to_name(e));
  esp_netif_init();
  esp_event_loop_create_default();
  uart_config_t u = {};
  u.baud_rate = BAUD; u.data_bits = UART_DATA_8_BITS; u.parity = UART_PARITY_DISABLE; u.stop_bits = UART_STOP_BITS_1;
#if BENCH
  u.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
#else
  u.flow_ctrl = UART_HW_FLOWCTRL_CTS_RTS;
  printf("\n[modem] notebook Wi-Fi modem (ESP-IDF) " __DATE__ " " __TIME__ "\n");
#endif
  u.rx_flow_ctrl_thresh = 100;
  u.source_clk = UART_SCLK_DEFAULT;
  uart_driver_install(MU, 8192, 4096, 0, nullptr, 0);
  uart_param_config(MU, &u);
  if (!BENCH) uart_set_pin(MU, PIN_TX, PIN_RX, PIN_RTS, PIN_CTS);
  wifi_start();                   /* joins the network saved last time, if any */
  esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, "pool.ntp.org");
  esp_sntp_init();
  ctlQ = xQueueCreate(4, sizeof(Ctl));
  xTaskCreate(ctlTask, "ctl", 4096, nullptr, 6, nullptr);
#if !BENCH
  xTaskCreate(consoleTask, "console", 4608, nullptr, 4, nullptr);
  ble_start(btChanged, btScanDone, mouseIn);    /* after Wi-Fi: the two share the radio */
#endif
  xTaskCreate(modemTask, "modem", 6144, nullptr, 12, nullptr);
  xTaskCreate(dnsTask, "dns", 4096, nullptr, 5, nullptr);
  xTaskCreate(webTask, "web", 8192, nullptr, 5, nullptr);
  tlsStart();                                   /* the Mac's connections to port 443, carried in TLS (tls.cpp) */
  for (int last = -1;; wait_ms(500)) {
    int st = wifi_status();
    if (st != last) { last = st; LOG("[wifi] status %d, ip %s\n", st, ipStr(wifi_ip()).c_str()); }
  }
}
