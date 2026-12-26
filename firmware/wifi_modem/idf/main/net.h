#pragma once
/* Small helpers for the modem on plain ESP-IDF: a string class with the few operations the web code needs, a TCP connection
 * on lwIP sockets, and time. (Replaces what the Arduino core used to provide.) */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <string>
#include <algorithm>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

using std::min;
using std::max;
template <class T, class L, class H> static inline T constrain(T v, L lo, H hi) { return v < (T)lo ? (T)lo : v > (T)hi ? (T)hi : v; }

static inline uint32_t ms_now() { return (uint32_t)(esp_timer_get_time() / 1000); }
static inline void wait_ms(uint32_t ms) { if (ms) vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); else taskYIELD(); }

class Str {
public:
  std::string s;
  Str() {}
  Str(const char *c) : s(c ? c : "") {}
  Str(const char *c, size_t n) : s(c, n) {}
  Str(const std::string &x) : s(x) {}
  explicit Str(char c) : s(1, c) {}
  explicit Str(int v) : s(std::to_string(v)) {}
  explicit Str(long v) : s(std::to_string(v)) {}
  explicit Str(unsigned v) : s(std::to_string(v)) {}
  unsigned length() const { return s.size(); }
  const char *c_str() const { return s.c_str(); }
  char operator[](unsigned i) const { return i < s.size() ? s[i] : 0; }
  const char *begin() const { return s.data(); }
  const char *end() const { return s.data() + s.size(); }
  Str substring(unsigned a) const { return a < s.size() ? Str(s.substr(a)) : Str(); }
  Str substring(unsigned a, unsigned b) const { if (a > b) std::swap(a, b); if (a >= s.size()) return Str(); return Str(s.substr(a, b - a)); }
  int indexOf(char c, unsigned from = 0) const { size_t p = s.find(c, from); return p == std::string::npos ? -1 : (int)p; }
  int indexOf(const Str &t, unsigned from = 0) const { size_t p = s.find(t.s, from); return p == std::string::npos ? -1 : (int)p; }
  int indexOf(const char *t, unsigned from = 0) const { size_t p = s.find(t, from); return p == std::string::npos ? -1 : (int)p; }
  int lastIndexOf(char c) const { size_t p = s.rfind(c); return p == std::string::npos ? -1 : (int)p; }
  int lastIndexOf(const char *t) const { size_t p = s.rfind(t); return p == std::string::npos ? -1 : (int)p; }
  bool startsWith(const Str &t) const { return s.compare(0, t.s.size(), t.s) == 0 && s.size() >= t.s.size(); }
  bool endsWith(const Str &t) const { return s.size() >= t.s.size() && s.compare(s.size() - t.s.size(), t.s.size(), t.s) == 0; }
  void trim();
  long toInt() const { return strtol(s.c_str(), nullptr, 10); }
  bool equalsIgnoreCase(const Str &t) const;
  void reserve(unsigned n) { s.reserve(n); }
  void toLowerCase() { for (auto &c : s) c = tolower((unsigned char)c); }
  void remove(unsigned i, unsigned n = 0xffffffffu) { if (i < s.size()) s.erase(i, n); }
  Str &operator+=(const Str &t) { s += t.s; return *this; }
  Str &operator+=(const char *t) { s += t; return *this; }
  Str &operator+=(char c) { s += c; return *this; }
  Str &operator+=(int v) { s += std::to_string(v); return *this; }
  bool operator==(const Str &t) const { return s == t.s; }
  bool operator!=(const Str &t) const { return s != t.s; }
  bool operator==(const char *t) const { return s == t; }
};
static inline Str operator+(const Str &a, const Str &b) { return Str(a.s + b.s); }
static inline Str operator+(const Str &a, const char *b) { return Str(a.s + b); }
static inline Str operator+(const char *a, const Str &b) { return Str(a + b.s); }
static inline Str operator+(const Str &a, char c) { return Str(a.s + c); }
static inline Str operator+(const Str &a, int v) { return Str(a.s + std::to_string(v)); }
static inline Str operator+(const Str &a, long v) { return Str(a.s + std::to_string(v)); }
static inline Str operator+(const Str &a, unsigned v) { return Str(a.s + std::to_string(v)); }

Str ipStr(uint32_t ip);                 /* network order */

/* A TCP connection: reads never block (read() = -1 when nothing has come), writes do until all is sent. Closed when it goes. */
class Conn {
public:
  Conn() {}
  explicit Conn(int f) : fd(f) {}
  ~Conn() { stop(); }
  Conn(const Conn &) = delete;
  Conn &operator=(const Conn &) = delete;
  bool connect(uint32_t ip, uint16_t port, uint32_t timeout_ms);
  int available();
  int read();
  int read(uint8_t *b, size_t n);
  size_t write(const uint8_t *b, size_t n);
  size_t write(uint8_t c) { return write(&c, 1); }
  size_t print(const char *t);
  size_t print(const Str &t) { return write((const uint8_t *)t.c_str(), t.length()); }
  size_t printf(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
  bool connected();
  void stop();
  void flush();                        /* throws away unread input (as Arduino's did): closing with unread data sends a reset */
  void setTimeout(uint32_t ms) { tmo = ms; }
  Str readStringUntil(char t);          /* waits up to the timeout for each character */
  uint16_t remotePort();
  uint32_t remoteIP();                  /* network order */
  void setNoDelay(bool on);
  explicit operator bool() const { return fd >= 0; }
  /* A client that asked with HTTP/1.1 (MicroWeb in DOS) does not take the closing of the connection for the end of a page
   * and loses its last lines; a body whose length is not known beforehand therefore goes to such a client in HTTP chunks. */
  bool v11 = false;                    /* set by the proxy from the request line */
  bool chunkAlloc();                   /* room for chunks(true); false: no memory, the reply then goes as before */
  void chunks(bool on);                /* true: what is written from now on is sent in chunks; false: the end of the body */
private:
  size_t raw(const uint8_t *b, size_t n);
  void chunkOut();
  int fd = -1;
  uint32_t tmo = 1000;
  uint8_t *cb = nullptr;               /* the chunk being filled */
  unsigned cn = 0;
  bool con = false;
};
