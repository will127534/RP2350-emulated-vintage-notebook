// Stand-ins so that idf/main/image.cpp can be tried on a computer (imgtest.cpp): a "connection" that is a file, a heap
// of a set size that counts what is taken from it, and the few helpers image.cpp uses. It takes the place of the real net.h
// when image.cpp and image.h are copied into one folder with it (see imgtest.cpp).
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <cctype>
#include <new>
#include <algorithm>
using std::min; using std::max;
template <class T, class L, class H> static inline T constrain(T v, L lo, H hi) { return v < (T)lo ? (T)lo : v > (T)hi ? (T)hi : v; }
static inline uint32_t ms_now() { return 0; }
static inline void wait_ms(uint32_t) {}

extern long h_heap, h_now, h_peak;      // bytes the pretend chip has free at the start; taken now; most ever taken
static inline void *h_take(size_t n, bool zero)
{
  if ((long)n + 16 > h_heap - h_now) return nullptr;    // the chip would say no as well
  size_t *p = (size_t *)(zero ? std::calloc(1, n + 16) : std::malloc(n + 16));
  p[0] = n;
  h_now += n + 16; h_peak = max(h_peak, h_now);
  return p + 2;
}
static inline void h_give(void *q) { if (!q) return; size_t *p = (size_t *)q - 2; h_now -= p[0] + 16; std::free(p); }
static inline unsigned esp_get_free_heap_size() { return (unsigned)max(0L, h_heap - h_now); }
#define malloc(n) h_take((n), false)
#define calloc(a, b) h_take((size_t)(a) * (b), true)
#define free(p) h_give(p)

struct Conn {
  FILE *f = nullptr;
  int available() { int c = fgetc(f); if (c < 0) return 0; ungetc(c, f); return 1; }
  bool connected() { return !feof(f); }
  int read(uint8_t *p, size_t n) { return (int)fread(p, 1, n, f); }
  size_t write(const uint8_t *p, size_t n) { return fwrite(p, 1, n, f); }
  size_t print(const char *t) { return fwrite(t, 1, strlen(t), f); }
  bool v11 = false;                     /* as the modem's Conn: the bench never asks for chunks */
  bool chunkAlloc() { return false; }
  void chunks(bool) {}
};
