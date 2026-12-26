#pragma once
/* Where a mouse keeps its buttons and its X / Y movement inside its input reports, read from the HID report descriptor ("report map").
 * A Bluetooth LE mouse sends its own report layout (often 12- or 16-bit movement, behind a report ID), not the 3-byte boot report.
 * Buttons and movement may sit in two different reports (one test mouse: report 1 = buttons and wheel, report 2 = X / Y).
 * Plain C++, no ESP-IDF: bench/host/hidtest.cpp runs it on a PC. */
#include <stdint.h>
#include <string.h>

struct MouseMap {
  bool ok;
  uint8_t id;                   /* report ID of the report with X / Y (0: the device has none) */
  uint8_t bid;                  /* report ID of the report with the buttons: the same one, or another */
  uint16_t btnOff; uint8_t btnN;        /* first button bit, number of buttons (0: none found) */
  uint16_t xOff, yOff; uint8_t xBits, yBits;
};

static inline uint32_t hidItemU(const uint8_t *p, int n)
{
  uint32_t v = 0;
  for (int i = 0; i < n; i++) v |= (uint32_t)p[i] << (8 * i);
  return v;
}

/* the first report that holds relative X and Y, and the buttons from it or, if it has none, from the first report that has; false if the
 * descriptor has no relative X and Y */
static inline bool hidParseMouse(const uint8_t *d, int n, MouseMap *out)
{
  enum { IDS = 8, USG = 16, STK = 4 };
  struct G { uint16_t page; uint8_t size, count, id; } g = {}, stack[STK];
  int sp = 0;
  uint32_t usage[USG]; int nu = 0; uint32_t umin = 0, umax = 0; bool haveRange = false;
  struct R { uint8_t id; bool used; uint16_t bits; MouseMap m; bool x, y; } rep[IDS];
  memset(rep, 0, sizeof rep);
  memset(out, 0, sizeof *out);

  for (int i = 0; i < n;) {
    uint8_t pre = d[i++];
    if (pre == 0xfe) {                          /* long item: size, tag, data */
      if (i + 2 > n) break;
      i += 2 + d[i];
      continue;
    }
    int sz = pre & 3; if (sz == 3) sz = 4;
    if (i + sz > n) break;
    uint32_t v = hidItemU(d + i, sz);
    i += sz;
    int type = (pre >> 2) & 3, tag = pre >> 4;
    if (type == 1) {                            /* global */
      switch (tag) {
      case 0: g.page = (uint16_t)v; break;
      case 7: g.size = (uint8_t)v; break;
      case 8: g.id = (uint8_t)v; break;
      case 9: g.count = (uint8_t)v; break;
      case 10: if (sp < STK) stack[sp++] = g; break;
      case 11: if (sp > 0) g = stack[--sp]; break;
      }
    } else if (type == 2) {                     /* local */
      uint32_t u = sz == 4 ? v : ((uint32_t)g.page << 16 | v);
      if (tag == 0) { if (nu < USG) usage[nu++] = u; }
      else if (tag == 1) { umin = u; haveRange = true; }
      else if (tag == 2) { umax = u; haveRange = true; }
    } else if (type == 0) {                     /* main */
      if (tag == 8) {                           /* Input */
        R *r = nullptr;
        for (int k = 0; k < IDS && !r; k++) if (rep[k].used && rep[k].id == g.id) r = &rep[k];
        for (int k = 0; k < IDS && !r; k++) if (!rep[k].used) { r = &rep[k]; r->used = true; r->id = g.id; r->m.id = g.id; }
        if (r) {
          bool variable = v & 2, constant = v & 1, relative = v & 4;
          if (variable && !constant) {
            for (int k = 0; k < g.count; k++) {
              uint32_t u = k < nu ? usage[k] : nu ? usage[nu - 1] : haveRange ? (umin + k <= umax ? umin + k : umax) : 0;
              uint16_t off = r->bits + k * g.size;
              if (u == 0x00090001u && !r->m.btnN) {           /* Button 1: the buttons follow it one bit each */
                r->m.btnOff = off;
                r->m.btnN = g.size == 1 ? (uint8_t)(g.count - k) : 1;
              } else if (u == 0x00010030u && relative && !r->x) { r->m.xOff = off; r->m.xBits = g.size; r->x = true; }
              else if (u == 0x00010031u && relative && !r->y) { r->m.yOff = off; r->m.yBits = g.size; r->y = true; }
            }
          }
          r->bits += (uint16_t)g.size * g.count;
        }
      }
      nu = 0; haveRange = false; umin = umax = 0;       /* locals end with every main item */
    }
  }
  for (int k = 0; k < IDS; k++) {
    if (rep[k].used && rep[k].x && rep[k].y && rep[k].m.xBits >= 2 && rep[k].m.xBits <= 32 && rep[k].m.yBits >= 2 && rep[k].m.yBits <= 32) {
      *out = rep[k].m;
      out->bid = out->id;
      for (int b = 0; b < IDS && !out->btnN; b++)
        if (rep[b].used && rep[b].m.btnN) { out->bid = rep[b].id; out->btnOff = rep[b].m.btnOff; out->btnN = rep[b].m.btnN; }
      out->ok = true;
      return true;
    }
  }
  return false;
}

static inline int32_t hidBits(const uint8_t *r, int n, unsigned off, unsigned bits, bool sign)
{
  uint32_t v = 0;
  for (unsigned i = 0; i < bits; i++) {
    unsigned b = off + i;
    if (b / 8 < (unsigned)n && (r[b / 8] >> (b % 8) & 1)) v |= 1u << i;
  }
  if (sign && bits < 32 && (v >> (bits - 1) & 1)) v |= ~0u << bits;
  return (int32_t)v;
}

/* r: one input report as it arrives over Bluetooth LE (without the report ID byte) */
static inline int hidDecodeButtons(const MouseMap &m, const uint8_t *r, int n)         /* a report with ID m.bid */
{
  return m.btnN ? hidBits(r, n, m.btnOff, m.btnN > 8 ? 8 : m.btnN, false) : 0;
}

static inline void hidDecodeMove(const MouseMap &m, const uint8_t *r, int n, int *dx, int *dy)   /* a report with ID m.id */
{
  *dx = hidBits(r, n, m.xOff, m.xBits, true);
  *dy = hidBits(r, n, m.yOff, m.yBits, true);
}

static inline void hidDecodeMouse(const MouseMap &m, const uint8_t *r, int n, int *buttons, int *dx, int *dy)     /* both in one report */
{
  *buttons = hidDecodeButtons(m, r, n);
  hidDecodeMove(m, r, n, dx, dy);
}
