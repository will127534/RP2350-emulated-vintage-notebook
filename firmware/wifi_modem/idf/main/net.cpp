#include "net.h"
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include "lwip/sockets.h"
#include "lwip/inet.h"

void note(const char *fmt, ...);

void Str::trim()
{
  size_t a = 0, b = s.size();
  while (a < b && isspace((unsigned char)s[a])) a++;
  while (b > a && isspace((unsigned char)s[b - 1])) b--;
  s = s.substr(a, b - a);
}

bool Str::equalsIgnoreCase(const Str &t) const
{
  if (s.size() != t.s.size()) return false;
  for (size_t i = 0; i < s.size(); i++) if (tolower((unsigned char)s[i]) != tolower((unsigned char)t.s[i])) return false;
  return true;
}

Str ipStr(uint32_t ip)
{
  struct in_addr a;
  a.s_addr = ip;
  char b[16];
  inet_ntoa_r(a, b, sizeof b);
  return Str(b);
}

bool Conn::connect(uint32_t ip, uint16_t port, uint32_t timeout_ms)
{
  stop();
  fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  int fl = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, fl | O_NONBLOCK);
  struct sockaddr_in a = {};
  a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = ip;
  int r = ::connect(fd, (struct sockaddr *)&a, sizeof a);
  if (r < 0 && errno != EINPROGRESS) { stop(); return false; }
  if (r < 0) {
    fd_set w; FD_ZERO(&w); FD_SET(fd, &w);
    struct timeval tv = { (long)(timeout_ms / 1000), (long)(timeout_ms % 1000) * 1000 };
    int e = 0; socklen_t el = sizeof e;
    if (select(fd + 1, nullptr, &w, nullptr, &tv) <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) < 0 || e) { stop(); return false; }
  }
  fcntl(fd, F_SETFL, fl);
  return true;
}

int Conn::available()
{
  if (fd < 0) return 0;
  int n = 0;
  return ioctl(fd, FIONREAD, &n) < 0 ? 0 : n;
}

int Conn::read()
{
  uint8_t c;
  return read(&c, 1) == 1 ? c : -1;
}

int Conn::read(uint8_t *b, size_t n)
{
  if (fd < 0) return -1;
  int k = recv(fd, b, n, MSG_DONTWAIT);
  return k > 0 ? k : -1;
}

enum { CHUNK = 512 };
size_t Conn::write(const uint8_t *b, size_t n)
{
  if (!con) return raw(b, n);
  for (size_t d = 0; d < n;) {
    size_t k = min(n - d, (size_t)(CHUNK - cn));
    memcpy(cb + cn, b + d, k);
    cn += k; d += k;
    if (cn == CHUNK) chunkOut();
  }
  return n;
}
void Conn::chunkOut()
{
  if (!cn) return;
  char h[12];
  int l = snprintf(h, sizeof h, "%x\r\n", cn);
  raw((const uint8_t *)h, l);
  raw(cb, cn);
  raw((const uint8_t *)"\r\n", 2);
  cn = 0;
}
bool Conn::chunkAlloc()
{
  if (!cb) cb = (uint8_t *)malloc(CHUNK);
  return cb != nullptr;
}
void Conn::chunks(bool on)
{
  if (on) { if (cb) { con = true; cn = 0; } return; }
  if (!con) return;
  chunkOut();
  con = false;
  raw((const uint8_t *)"0\r\n\r\n", 5);
}
size_t Conn::raw(const uint8_t *b, size_t n)
{
  size_t d = 0;
  uint32_t t0 = ms_now();
  while (fd >= 0 && d < n) {
    int k = send(fd, b + d, n - d, 0);
    if (k > 0) { d += k; continue; }
    if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) { wait_ms(1); continue; }
    note("send error %d after %u of %u", errno, (unsigned)d, (unsigned)n);
    break;
  }
  if (ms_now() - t0 > 10000) note("send of %u took %u ms", (unsigned)n, (unsigned)(ms_now() - t0));   /* the Mac stopped reading */
  return d;
}

size_t Conn::print(const char *t) { return write((const uint8_t *)t, strlen(t)); }

size_t Conn::printf(const char *fmt, ...)
{
  char b[512];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  if (n < 0) return 0;
  if ((size_t)n < sizeof b) return write((const uint8_t *)b, n);
  std::string big(n + 1, '\0');
  va_start(ap, fmt);
  vsnprintf(&big[0], n + 1, fmt, ap);
  va_end(ap);
  return write((const uint8_t *)big.data(), n);
}

bool Conn::connected()
{
  if (fd < 0) return false;
  uint8_t c;
  int k = recv(fd, &c, 1, MSG_PEEK | MSG_DONTWAIT);
  if (k > 0) return true;
  if (k == 0) return false;                     /* the other side closed */
  return errno == EAGAIN || errno == EWOULDBLOCK;
}

void Conn::flush()
{
  uint8_t b[128];
  while (fd >= 0 && recv(fd, b, sizeof b, MSG_DONTWAIT) > 0) {}
}

void Conn::stop()
{
  if (fd >= 0) { close(fd); fd = -1; }
  free(cb); cb = nullptr; con = false; cn = 0;      /* a body cut off here ends without its last chunk: the client sees that it is not whole */
}

Str Conn::readStringUntil(char t)
{
  Str l;
  uint32_t t0 = ms_now();
  while (ms_now() - t0 < tmo) {
    int c = read();
    if (c < 0) { if (!connected()) break; wait_ms(1); continue; }
    if (c == t) break;
    l += (char)c;
    t0 = ms_now();
  }
  return l;
}

uint16_t Conn::remotePort()
{
  struct sockaddr_in a; socklen_t l = sizeof a;
  return fd >= 0 && getpeername(fd, (struct sockaddr *)&a, &l) == 0 ? ntohs(a.sin_port) : 0;
}

uint32_t Conn::remoteIP()
{
  struct sockaddr_in a; socklen_t l = sizeof a;
  return fd >= 0 && getpeername(fd, (struct sockaddr *)&a, &l) == 0 ? a.sin_addr.s_addr : 0;
}

void Conn::setNoDelay(bool on)
{
  int v = on;
  if (fd >= 0) setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &v, sizeof v);
}
