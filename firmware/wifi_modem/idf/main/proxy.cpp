#include "proxy.h"
#include "image.h"
#include "lwip/ip4.h"
#include "lwip/prot/tcp.h"
#include "lwip/prot/ip.h"
#include "lwip/tcp.h"
#include "lwip/priv/tcp_priv.h"

#define US PP_HTONL(LWIP_MAKEU32(10, 0, 5, 1))
static struct netif *macIf;
static netif_output_fn realOut;
static struct { uint16_t port; uint32_t ip; } tab[128];         /* network order ports */
static struct { uint32_t ip; char name[64]; } names[24];
static int nameNext;

static char ring[4096];
static unsigned ringPos;
static portMUX_TYPE ringMux = portMUX_INITIALIZER_UNLOCKED;
void note(const char *fmt, ...)
{
  char t[140];
  int n = snprintf(t, sizeof t, "%lu ", (unsigned long)ms_now());
  va_list a;
  va_start(a, fmt);
  n += vsnprintf(t + n, sizeof t - n, fmt, a);
  va_end(a);
  n = min(n, (int)sizeof t - 2);
  t[n++] = '\n';
  portENTER_CRITICAL(&ringMux);
  for (int i = 0; i < n; i++) ring[ringPos++ % sizeof ring] = t[i];
  portEXIT_CRITICAL(&ringMux);
}

void noteDump(Conn &c)
{
  unsigned e = ringPos, b = e > sizeof ring ? e - sizeof ring : 0;
  for (; b < e; b += 256) { uint8_t t[256]; unsigned n = min(256u, e - b); for (unsigned i = 0; i < n; i++) t[i] = ring[(b + i) % sizeof ring]; c.write(t, n); }
}

/* one's complement update of a checksum for a changed 32-bit address */
static uint16_t fix(uint16_t sum, uint32_t a, uint32_t b)
{
  uint32_t s = (uint16_t)~sum;
  s += (uint16_t)~(a & 0xffff); s += (uint16_t)~(a >> 16);
  s += b & 0xffff; s += b >> 16;
  while (s >> 16) s = (s & 0xffff) + (s >> 16);
  return ~s;
}

static struct tcp_hdr *web(struct pbuf *p, bool in, struct ip_hdr **ip)
{
  struct ip_hdr *h = (struct ip_hdr *)p->payload;
  if (p->len < 40 || IPH_V(h) != 4 || IPH_PROTO(h) != IP_PROTO_TCP || (IPH_OFFSET(h) & PP_HTONS(IP_OFFMASK | IP_MF)) || p->len < IPH_HL_BYTES(h) + 20) return nullptr;
  struct tcp_hdr *t = (struct tcp_hdr *)((uint8_t *)h + IPH_HL_BYTES(h));
  *ip = h;
  uint16_t port = in ? t->dest : t->src;
  return port == PP_HTONS(80) || port == PP_HTONS(443) ? t : nullptr;          /* 443: the TLS carrier, tls.cpp */
}

/* MacTCP uses the same port again within seconds, while our side still keeps it closed for two minutes and would refuse it. */
static void freePort(uint16_t port)
{
  for (struct tcp_pcb *p = tcp_tw_pcbs; p; p = p->next)
    if (p->remote_port == port && ip_2_ip4(&p->remote_ip)->addr == PP_HTONL(LWIP_MAKEU32(10, 0, 5, 2))) { note("port %u again", port); tcp_abort(p); return; }
}

/* MSS clamping: every TCP connection the Mac opens (to us, through the proxy or through NAT) gets segments of at most 536 bytes.
 * MacTCP offers 1460 to its direct neighbour 10.0.5.1, but MacPPP drops long frames arriving at our link's pace: the modem's own test card
 * and any big page from 10.0.5.1 stalled on a 1 KB segment that every resend lost (all frames left the RP2350 with a good FCS, 2026-12-20).
 * Sites through the proxy already got 536, MacTCP's size for distant hosts. */
#define MAC_MSS 536
volatile uint32_t mssClamped;
static void clampMss(struct pbuf *p)
{
  struct ip_hdr *h = (struct ip_hdr *)p->payload;
  if (p->len < 44 || IPH_V(h) != 4 || IPH_PROTO(h) != IP_PROTO_TCP || (IPH_OFFSET(h) & PP_HTONS(IP_OFFMASK))) return;
  int hl = IPH_HL_BYTES(h);
  struct tcp_hdr *t = (struct tcp_hdr *)((uint8_t *)h + hl);
  if (p->len < hl + 20 || !(TCPH_FLAGS(t) & TCP_SYN)) return;
  int tl = TCPH_HDRLEN_BYTES(t);
  if (p->len < hl + tl) return;
  uint8_t *o = (uint8_t *)t + 20, *e = (uint8_t *)t + tl;
  while (o < e && *o != 0) {
    if (*o == 1) { o++; continue; }
    if (o + 1 >= e || o[1] < 2 || o + o[1] > e) return;
    if (o[0] == 2 && o[1] == 4) {
      uint16_t m = o[2] << 8 | o[3];
      if (m > MAC_MSS) {
        uint32_t s = (uint16_t)~lwip_ntohs(t->chksum);           /* one's complement update for the changed 16-bit word */
        s += (uint16_t)~m; s += MAC_MSS;
        while (s >> 16) s = (s & 0xffff) + (s >> 16);
        t->chksum = lwip_htons((uint16_t)~s);
        o[2] = MAC_MSS >> 8; o[3] = MAC_MSS & 0xff;
        mssClamped++;
      }
      return;
    }
    o += o[1];
  }
}

/* Window clamping, off unless set from the console (tc <bytes>, 0 = off): cuts the window in every packet from the Mac before lwIP (or a
 * server behind NAT) sees it, so no more than that is ever on its way to the Mac. Made to find out why pages were slow (2026-12-21): the Mac
 * lost the second of any two packets that reached it back to back, and every loss cost a retransmission wait of 1.4 s. A clamp of two packets
 * did not help (the second was still lost); the cure is the pause after each frame in pico-mac src/wifi_link.c. With that pause the Mac's own
 * window (2920) is faster than a clamp: 24.5 s against 27.6 s for the same article. */
volatile uint32_t macWindow = 0, wndClamped;
static void clampWnd(struct pbuf *p)
{
  struct ip_hdr *h = (struct ip_hdr *)p->payload;
  uint32_t lim = macWindow;
  if (!lim || p->len < 40 || IPH_V(h) != 4 || IPH_PROTO(h) != IP_PROTO_TCP || (IPH_OFFSET(h) & PP_HTONS(IP_OFFMASK))) return;
  int hl = IPH_HL_BYTES(h);
  if (p->len < hl + 20) return;
  struct tcp_hdr *t = (struct tcp_hdr *)((uint8_t *)h + hl);
  uint16_t w = lwip_ntohs(t->wnd);
  if (w <= lim) return;
  uint32_t s = (uint16_t)~lwip_ntohs(t->chksum);                 /* one's complement update for the changed 16-bit word */
  s += (uint16_t)~w; s += lim;
  while (s >> 16) s = (s & 0xffff) + (s >> 16);
  t->chksum = lwip_htons((uint16_t)~s);
  t->wnd = lwip_htons((uint16_t)lim);
  wndClamped = wndClamped + 1;
}

/* TCP trace for the console (tw = start, td = print): what the Mac and we say to each other, to see who is waiting for whom.
 * Per packet: ms, direction, flags, the Mac's port, sequence and acknowledgement (low 16 bits), window, bytes of data. */
struct Tr { uint32_t ms; uint16_t port, seq, ack, win, len; uint8_t out, flags; };
static Tr *tr;
static volatile int trN;
#define TR_MAX 400
static void trace(struct pbuf *p, bool out)
{
  if (!tr || trN >= TR_MAX) return;
  struct ip_hdr *h = (struct ip_hdr *)p->payload;
  if (p->len < 40 || IPH_V(h) != 4 || IPH_PROTO(h) != IP_PROTO_TCP) return;
  int hl = IPH_HL_BYTES(h);
  struct tcp_hdr *t = (struct tcp_hdr *)((uint8_t *)h + hl);
  tr[trN] = { ms_now(), lwip_ntohs(out ? t->dest : t->src), (uint16_t)lwip_ntohl(t->seqno), (uint16_t)lwip_ntohl(t->ackno), lwip_ntohs(t->wnd),
              (uint16_t)(lwip_ntohs(IPH_LEN(h)) - hl - TCPH_HDRLEN_BYTES(t)), out, (uint8_t)TCPH_FLAGS(t) };
  trN = trN + 1;
}
void traceStart() { if (!tr) tr = (Tr *)malloc(TR_MAX * sizeof(Tr)); trN = 0; }
void traceDump()
{
  for (int i = 0; tr && i < trN; i++)
    printf("[tcp] %lu %s port %u seq %u ack %u win %u data %u%s%s%s\n", (unsigned long)tr[i].ms, tr[i].out ? "to Mac  " : "from Mac", tr[i].port, tr[i].seq, tr[i].ack,
           tr[i].win, tr[i].len, tr[i].flags & TCP_SYN ? " SYN" : "", tr[i].flags & TCP_FIN ? " FIN" : "", tr[i].flags & TCP_PSH ? " PSH" : "");
}

/* linker --wrap: PPP hands every packet from the Mac to ip4_input() */
extern "C" err_t __real_ip4_input(struct pbuf *p, struct netif *inp);
extern "C" err_t __wrap_ip4_input(struct pbuf *p, struct netif *inp)
{
  struct ip_hdr *h;
  struct tcp_hdr *t;
  if (inp == macIf && macIf) { clampMss(p); trace(p, false); clampWnd(p); }     /* the trace shows what the Mac really said */
  if (inp == macIf && macIf && (t = web(p, true, &h))) {
    uint32_t d = h->dest.addr;
    auto &e = tab[lwip_ntohs(t->src) & 127];
    if ((TCPH_FLAGS(t) & (TCP_SYN | TCP_ACK)) == TCP_SYN) { e.port = t->src; e.ip = d == US ? 0 : d; freePort(lwip_ntohs(t->src)); }
    if (d != US && e.port == t->src && e.ip == d) {
      h->dest.addr = US;
      IPH_CHKSUM_SET(h, fix(IPH_CHKSUM(h), d, US));
      t->chksum = fix(t->chksum, d, US);
    }
  }
  return __real_ip4_input(p, inp);
}

static err_t macOut(struct netif *n, struct pbuf *p, const ip4_addr_t *a)
{
  struct ip_hdr *h;
  struct tcp_hdr *t;
  trace(p, true);
  if ((t = web(p, false, &h)) && h->src.addr == US) {
    auto &e = tab[lwip_ntohs(t->dest) & 127];
    if (e.port == t->dest && e.ip) {
      h->src.addr = e.ip;
      IPH_CHKSUM_SET(h, fix(IPH_CHKSUM(h), US, e.ip));
      t->chksum = fix(t->chksum, US, e.ip);
    }
  }
  return realOut(n, p, a);
}

void proxyStart(struct netif *mac)
{
  if (macIf) return;
  realOut = mac->output;
  mac->output = macOut;
  macIf = mac;
}

uint32_t proxyOrigin(uint16_t port)
{
  auto &e = tab[port & 127];
  return e.port == lwip_htons(port) ? e.ip : 0;
}

void proxyName(uint32_t ip, const char *name)
{
  int i;
  for (i = 0; i < 24 && names[i].ip != ip; i++) {}
  if (i == 24) { i = nameNext; nameNext = (nameNext + 1) % 24; }
  strlcpy(names[i].name, name, sizeof names[i].name);
  names[i].ip = ip;
}

void proxyNameOf(uint32_t ip, char *name, size_t room)
{
  name[0] = 0;
  for (int i = 0; ip && i < 24; i++)
    if (names[i].ip == ip) { strlcpy(name, names[i].name, room); return; }
}

static bool has(const Str &headers, const char *name)
{
  Str k = "\n" + headers;
  k.toLowerCase();
  return k.indexOf(Str("\n") + name) >= 0;
}

static Str lineFrom(Conn &s)
{
  Str l;
  uint32_t t0 = ms_now();
  while (ms_now() - t0 < 15000 && l.length() < 2000) {
    int c = s.read();
    if (c < 0) { if (!s.connected()) break; wait_ms(1); continue; }
    if (c == '\n') return l;
    if (c != '\r') l += (char)c;
  }
  return l;
}

/* MacWeb goes by the name: it hands anything called .gif to a viewer program, whatever the type says. So picture links get "?.xbm"
 * (or "&.xbm") on the way to the Mac, and lose it again on the way out. */
static Str mark(const Str &u) { return u.length() && !u.startsWith("data:") ? u + (u.indexOf('?') < 0 ? "?.xbm" : "&.xbm") : u; }

static bool unmark(Str &req)
{
  int e = req.lastIndexOf(" HTTP/");
  if (e < 0) e = req.length();
  if (e < 5 || (req.substring(e - 5, e) != "?.xbm" && req.substring(e - 5, e) != "&.xbm")) return false;
  req.remove(e - 5, 5);
  return true;
}

/* MacWeb knows only the named letters of HTML 2 and Latin-1 bytes; newer punctuation becomes plain characters. */
static const char *plain(uint32_t u)
{
  switch (u) {
    case 0x2018: case 0x2019: case 0x201a: case 0x2032: return "'";
    case 0x201c: case 0x201d: case 0x201e: case 0x2033: return "\"";
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2212: return "-";
    case 0x2014: case 0x2015: return "--";
    case 0x2026: return "...";
    case 0x2022: case 0xb7: return "*";
    case 0xd7: return "x";
    case 0x2122: return "(TM)";
    case 0x20ac: return "EUR";
    case 0x2190: return "<-"; case 0x2192: return "->";
    case 0xa0: case 0x2002: case 0x2003: case 0x2009: case 0x202f: return " ";
    case 0xad: case 0x200b: case 0x200c: case 0x200d: case 0x200e: case 0x200f: case 0xfeff: case 0xfe0f: return "";
  }
  return nullptr;
}
static const struct { const char *n; uint16_t u; } names8[] = {
  {"rsquo",0x2019},{"lsquo",0x2018},{"rdquo",0x201d},{"ldquo",0x201c},{"mdash",0x2014},{"ndash",0x2013},{"hellip",0x2026},{"nbsp",0xa0},
  {"bull",0x2022},{"middot",0xb7},{"times",0xd7},{"trade",0x2122},{"euro",0x20ac},{"larr",0x2190},{"rarr",0x2192},{"minus",0x2212},
  {"copy",0xa9},{"reg",0xae},{"raquo",0xbb},{"laquo",0xab},{"deg",0xb0},{"pound",0xa3},{"shy",0xad},{"apos",39},{"zwnj",0x200c}};

struct Html {                   /* copies a page through, editing <IMG SRC=...> and <INPUT SRC=...>, without scripts, style sheets and comments */
  Conn &c;
  Str tag;
  bool in = false;
  const char *skip = nullptr;           /* leaving out everything up to this */
  uint8_t skipAt = 0;
  uint8_t depth = 0;                    /* tables inside tables */
  uint32_t flat = 0;                    /* bit n: the table at depth n is unfolded */
  uint8_t more = 0, seqn = 0, seq[4];   /* a UTF-8 character under way */
  char ent[10];                         /* "&..." under way */
  uint8_t entn = 0;
  uint8_t o[1400];                      /* about one packet */
  int n = 0;
  Html(Conn &k) : c(k) { tag.reserve(256); }
  void flush() { if (n) c.write(o, n); n = 0; }
  void put(char ch) { if (n == sizeof o) flush(); o[n++] = ch; }
  void put(const Str &s) { for (unsigned i = 0; i < s.length(); i++) put(s[i]); }
  bool attr(const char *name, int &a, int &e)           /* where in the tag is the value of name=... */
  {
    Str l = tag;
    l.toLowerCase();
    int n = strlen(name);
    for (int i = 4; (i = l.indexOf(name, i)) >= 0; i += n) {
      if (!isspace(l[i - 1]) && l[i - 1] != '"' && l[i - 1] != '\'') continue;
      for (a = i + n; a < (int)l.length() && isspace(l[a]); a++) {}
      if (l[a] != '=') continue;
      for (a++; a < (int)l.length() && isspace(l[a]); a++) {}
      char q = l[a] == '"' || l[a] == '\'' ? l[a++] : 0;
      for (e = a; e < (int)l.length() && (q ? l[e] != q : !isspace(l[e]) && l[e] != '>'); e++) {}
      return true;
    }
    return false;
  }
  void set(int a, int e, const Str &v) { tag = tag.substring(0, a) + v + tag.substring(e); }
  void drop(const char *name)           /* name=... out of the tag */
  {
    int a, e;
    if (!attr(name, a, e)) return;
    Str l = tag.substring(0, a);
    l.toLowerCase();
    int i = l.lastIndexOf(name);
    if (i < 0) return;
    if (e < (int)tag.length() && (tag[e] == '"' || tag[e] == '\'')) e++;
    tag = tag.substring(0, i) + tag.substring(e);
  }
  void uni(uint32_t u)                  /* one character of text */
  {
    const char *t = plain(u);
    if (t) while (*t) put(*t++);
    else if (u < 0x100) put((char)u);
    else put('?');
  }
  void entity()                         /* ent[] holds "&name" or "&#123" */
  {
    uint32_t u = 0;
    ent[entn] = 0;
    if (ent[1] == '#') u = ent[2] == 'x' || ent[2] == 'X' ? strtoul(ent + 3, nullptr, 16) : strtoul(ent + 2, nullptr, 10);
    else for (auto &k : names8) if (!strcmp(k.n, ent + 1)) u = k.u;
    if (u == 39 || u >= 0xa0) uni(u);
    else { for (int i = 0; i < entn; i++) put(ent[i]); put(';'); }
    entn = 0;
  }
  void raw() { for (int i = 0; i < seqn; i++) put((char)seq[i]); seqn = more = 0; }
  void text(char ch)
  {
    uint8_t b = ch;
    if (more) {
      if ((b & 0xc0) == 0x80) {
        seq[seqn++] = b;
        if (!--more) {
          uint32_t u = seq[0] & (0xff >> (seqn + 1));
          for (int i = 1; i < seqn; i++) u = u << 6 | (seq[i] & 63);
          seqn = 0;
          uni(u);
        }
        return;
      }
      raw();                            /* it was a Latin-1 letter after all */
    }
    if (entn) {
      if (ch == ';') { entity(); return; }
      if ((isalnum(b) || b == '#') && entn < sizeof ent - 1) { ent[entn++] = ch; return; }
      for (int i = 0; i < entn; i++) put(ent[i]);
      entn = 0;
    }
    if (ch == '&') { ent[0] = ch; entn = 1; return; }
    if (b >= 0xc2 && b < 0xf5) { seq[0] = b; seqn = 1; more = b < 0xe0 ? 1 : b < 0xf0 ? 2 : 3; return; }
    put(ch);
  }
  void flushText() { if (more) raw(); for (int i = 0; i < entn; i++) put(ent[i]); entn = 0; }
  static bool is(const Str &l, const char *name)     /* "<name" and not a longer name */
  {
    int n = strlen(name);
    return l.startsWith(name) && ((int)l.length() <= n || !isalnum((uint8_t)l[n]));
  }
  /* Layout tables: MacWeb works out a table inside a table again for every level (minutes on a Mac Plus) and shows nothing until
   * the outer one is complete, and they are made for windows wider than this one. So a table that is inside another or about as
   * wide as the window becomes running text, a line per row; a small table stays. True: this tag is dealt with. */
  bool table(const Str &l)
  {
    int a, e;
    if (is(l, "<table")) {
      bool f = depth > 0;
      if (attr("width", a, e)) { Str v = tag.substring(a, e); long w = v.toInt(); f |= v.indexOf('%') >= 0 ? w >= 90 : w >= MAXW; }
      if (depth < 31) depth++;
      if (f) flat |= 1u << depth; else flat &= ~(1u << depth);
      if (f) put(Str("<P>"));
      return f;
    }
    bool f = flat >> depth & 1;
    if (is(l, "</table")) { if (depth) depth--; if (f) put(Str("<P>")); return f; }
    if (!f) return false;
    if (is(l, "<tr")) { put(Str("<BR>")); return true; }
    if (is(l, "<td") || is(l, "<th")) { put(' '); return true; }
    return is(l, "</tr") || is(l, "</td") || is(l, "</th") || is(l, "<tbody") || is(l, "</tbody") || is(l, "<thead") || is(l, "</thead") || is(l, "<tfoot") ||
           is(l, "</tfoot") || is(l, "<col") || is(l, "<colgroup") || is(l, "</colgroup") || is(l, "<caption") || is(l, "</caption");
  }
  void done()
  {
    int a, e;
    Str l = tag.substring(0, 12);
    l.toLowerCase();
    if (!tag.endsWith("/>")) {
      if (is(l, "<style")) skip = "</style";
      else if (is(l, "<script")) skip = "</script";
      else if (is(l, "<svg")) skip = "</svg";
    }
    if (skip || is(l, "<link") || is(l, "<script") || is(l, "</script") || is(l, "</style") || is(l, "</svg")) { tag = ""; in = false; skipAt = 0; return; }
    if (table(l)) { tag = ""; in = false; return; }
    l = tag.substring(0, 6);
    l.toLowerCase();
    if ((l.startsWith("<img") || l == "<input") && attr("src", a, e)) {
      /* FrogFind puts its pictures into a page 160 dots wide ("/thumbnail?i=...&s=s", with that WIDTH and HEIGHT) and
       * gives the same picture up to about 430 x 400 without the "s=s": the address its own "see it larger" page uses.
       * On this panel 160 dots are 24 mm, so the larger one is asked for and the page's size for it is taken out. */
      Str src = tag.substring(a, e);
      int th = src.indexOf("/thumbnail?"), sm = th >= 0 ? src.indexOf("&s=s", th) : -1, n = 4;
      if (th >= 0 && sm < 0) { sm = src.indexOf("&amp;s=s", th); n = 8; }
      bool larger = sm >= 0 && (sm + n == (int)src.length() || src[sm + n] == '&');
      if (larger) src.remove(sm, n);
      set(a, e, mark(src));
      if (larger) { drop("width"); drop("height"); }
      if (attr("width", a, e)) {
        Str v = tag.substring(a, e);
        long w = v.toInt();
        if (w > MAXW && v.indexOf('%') < 0) {           /* wider than the window: shrink it to fit */
          set(a, e, Str(MAXW));
          if (attr("height", a, e) && tag.substring(a, e).indexOf('%') < 0) set(a, e, Str(max(1L, tag.substring(a, e).toInt() * MAXW / w)));
        }
      }
    }
    put(tag);
    tag = "";
    in = false;
  }
  void feed(const uint8_t *p, int k)
  {
    while (k--) {
      char ch = *p++;
      if (skip) {
        if (tolower((uint8_t)ch) == skip[skipAt]) skipAt++;
        else if (skip[0] == '-' && ch == '-' && skipAt == 2) {}         /* "--->" */
        else skipAt = ch == skip[0];
        if (!skip[skipAt]) {            /* the end tag's "</name" has passed: its rest up to '>' goes too */
          in = skip[0] == '<';
          tag = in ? skip : "";
          skip = nullptr;
        }
        continue;
      }
      if (!in) { if (ch == '<') { flushText(); in = true; tag = "<"; } else text(ch); continue; }
      tag += ch;
      if (tag.length() == 4 && tag == "<!--") { tag = ""; in = false; skip = "-->"; skipAt = 0; continue; }
      if (ch == '>') done();
      else if (tag.length() > 1500) { put(tag); tag = ""; in = false; }
    }
  }
  void end() { flushText(); put(tag); flush(); }
};

static void sorry(Conn &c, const char *what)
{
  c.printf("HTTP/1.0 502 No answer\r\nContent-Type: text/html\r\n\r\n<HTML><HEAD><TITLE>No answer</TITLE></HEAD><BODY><H2>No answer</H2><P>%s</P></BODY></HTML>\r\n", what);
}

/* the Mac's request, as the site gets it: HTTP/1.0, one connection for each */
static void sendRequest(Conn &s, uint32_t ip, const Str &req, const Str &headers)
{
  int sp = req.lastIndexOf(" HTTP/");
  s.print((sp > 0 ? req.substring(0, sp) : req) + " HTTP/1.0\r\n");
  for (int i = 0; i < (int)headers.length();) {
    int e = headers.indexOf('\n', i);
    if (e < 0) e = headers.length();
    Str l = headers.substring(i, e), k = l;
    k.toLowerCase();
    if (l.length() && !k.startsWith("connection:") && !k.startsWith("accept-encoding:") && !k.startsWith("proxy-")) s.print(l + "\r\n");
    i = e + 1;
  }
  if (!has(headers, "host:")) for (auto &n : names) if (n.ip == ip) s.printf("Host: %s\r\n", n.name);
  s.print("Connection: close\r\n\r\n");
}

/* the site's status line and headers; false = no reply */
static bool readHead(Conn &s, bool marked, Str &status, Str &type, Str &keep, bool &chunked, long *clen = nullptr)
{
  status = lineFrom(s);
  if (!status.startsWith("HTTP/")) return false;
  for (;;) {
    Str l = lineFrom(s), k = l;
    if (!l.length()) break;
    k.toLowerCase();
    if (k.startsWith("content-type:")) { type = k.substring(13); type.trim(); }
    if (k.startsWith("transfer-encoding:") && k.indexOf("chunked") > 0) { chunked = true; continue; }
    if (clen && k.startsWith("content-length:")) *clen = strtol(k.c_str() + 15, nullptr, 10);
    if (marked && k.startsWith("location:")) { Str u = l.substring(9); u.trim(); l = "Location: " + mark(u); }
    if (!k.startsWith("connection:") && !k.startsWith("keep-alive:") && !k.startsWith("content-length:")) keep += l + "\r\n";
  }
  return true;
}

/* The same picture again for image.cpp (pictures that come out of order are decoded band by band, one fetch for each
 * band). The fetch before is ended first: two open connections would be two receive windows of memory. */
struct Refetch : Again {
  Conn &first;
  uint32_t ip;
  const Str &req, &headers;
  Conn *s = nullptr;
  Body *b = nullptr;
  Refetch(Conn &f, uint32_t i, const Str &r, const Str &h) : first(f), ip(i), req(r), headers(h) {}
  ~Refetch() { delete b; delete s; }
  Body *open() override
  {
    Str status, type, keep;
    bool chunked = false;
    first.stop();
    delete b; b = nullptr;
    delete s;
    s = new Conn;
    if (!s->connect(ip, 80, 10000)) return nullptr;
    sendRequest(*s, ip, req, headers);
    if (!readHead(*s, false, status, type, keep, chunked) || status.indexOf(" 200") < 0 || !type.startsWith("image/")) return nullptr;
    return b = new Body(*s, chunked);
  }
};

void proxyServe(Conn &c, uint32_t ip, const Str &request, const Str &headers, int bodyLen)
{
  Str req = request;
  bool marked = unmark(req), chunked = false;
  Conn s;
  uint8_t b[1024];
  long clen = -1;
  c.v11 = request.endsWith("HTTP/1.1");
  if (!s.connect(ip, 80, 10000)) { note("no answer from %s", ipStr(ip).c_str()); if (marked) noPicture(c); else sorry(c, "The site did not answer."); return; }
  sendRequest(s, ip, req, headers);
  for (uint32_t t0 = ms_now(); bodyLen > 0 && ms_now() - t0 < 20000;) {
    int n = c.available() ? c.read(b, min(bodyLen, (int)sizeof b)) : 0;
    if (n > 0) { s.write(b, n); bodyLen -= n; } else wait_ms(1);
  }
  Str status, type, keep;
  if (!readHead(s, marked, status, type, keep, chunked, &clen)) { note("empty reply: %s", req.substring(0, 60).c_str()); if (marked) noPicture(c); else sorry(c, "The site closed the connection."); return; }
  Body body(s, chunked);
  if (marked && status.indexOf(" 200") < 0 && status.indexOf(" 30") < 0) { note("%s: %s", status.substring(0, 20).c_str(), req.substring(0, 60).c_str()); noPicture(c); return; }
  /* pictures become X-Bitmaps for MacWeb (and Netscape reads those too); an HTTP/1.1 client is MicroWeb or mTCP in DOS,
   * which cannot read them but decodes GIF, JPEG and PNG itself: it gets the picture as the site sent it */
  if (type.startsWith("image/") && !type.startsWith("image/x-x") && status.indexOf(" 200") > 0 && !req.startsWith("HEAD") && !c.v11) {
    static SemaphoreHandle_t one = xSemaphoreCreateMutex();      /* one picture at a time: memory */
    xSemaphoreTake(one, portMAX_DELAY);
    uint32_t t0 = ms_now();
    Refetch again(s, ip, req, headers);
    const char *r = imageToXbm(body, c, type.c_str(), req.startsWith("GET") ? &again : nullptr);
    Str result(r);                                              /* the text may be the converter's one buffer */
    c.chunks(false);
    xSemaphoreGive(one);
    note("pic %s: %s, %lu ms, free %u, least %u, %s", type.c_str() + 6, result.c_str(), (unsigned long)(ms_now() - t0), (unsigned)esp_get_free_heap_size(), (unsigned)esp_get_minimum_free_heap_size(), req.substring(0, 50).c_str());
    return;
  }
  /* For a client that asked with HTTP/1.1 the end of the body must be in the reply itself: its length when the body
   * goes through unchanged and the site gave one, chunks otherwise (a filtered page has no length beforehand). */
  bool html = type.startsWith("text/html"), nobody = req.startsWith("HEAD") || status.indexOf(" 204") > 0 || status.indexOf(" 304") > 0;
  bool len = c.v11 && !nobody && !html && !chunked && clen >= 0;
  bool ch = c.v11 && !nobody && !len && c.chunkAlloc();
  if ((len || ch) && status.startsWith("HTTP/1.0")) status = "HTTP/1.1" + status.substring(8);
  c.print(status + "\r\n" + keep);
  if (len) c.printf("Content-Length: %ld\r\nConnection: close\r\n", clen);
  if (ch) c.print("Transfer-Encoding: chunked\r\nConnection: close\r\n");
  c.print("\r\n");
  c.chunks(ch);
  int n;
  if (html) {
    Html h(c);
    while (c.connected() && (n = body.read(b, sizeof b)) > 0) h.feed(b, n);
    h.end();
  } else while (c.connected() && (n = body.read(b, sizeof b)) > 0) c.write(b, n);
  if ((n = body.read(b, 1)) <= 0) c.chunks(false);              /* the last chunk only when the site's body was read to its end */
}
