#include "image.h"
#include "miniz.h"

#define MAXH 1200
/* What stays free while a picture is held in bands. On the notebook's modem with Bluetooth on (87 KB free before a
 * picture) the free memory stood at about 26 KB during a banded picture with 40000 here, and dipped to 16 KB and once
 * to 4 KB when data came in bursts (log of 2026-12-23). */
#define BAND_RESERVE 44000

/* ---------------------------------------------------------------- input */
int Body::raw(uint8_t *p, int n)
{
  for (uint32_t t0 = ms_now(); ms_now() - t0 < 15000;) {
    if (s.available()) return s.read(p, n);
    if (!s.connected()) return 0;
    wait_ms(1);
  }
  return 0;
}

int Body::read(uint8_t *p, int n)
{
  if (end) return 0;
  if (chunked && !left) {
    uint8_t c = 0;
    long v = 0;
    bool digits = false, ext = false;
    if (!first) while (raw(&c, 1) == 1 && c != '\n') {}         /* the line end after the last chunk */
    first = false;
    for (;;) {
      if (raw(&c, 1) != 1) { end = true; return 0; }
      if (c == '\n') { if (digits) break; continue; }
      if (c == ';') ext = true;
      if (!ext && isxdigit(c)) { v = v * 16 + (c <= '9' ? c - '0' : (c | 32) - 'a' + 10); digits = true; }
    }
    if (!v) { end = true; return 0; }
    left = v;
  }
  int k = raw(p, chunked ? (int)min((long)n, left) : n);
  if (k <= 0) { end = true; return 0; }
  if (chunked) left -= k;
  return k;
}

struct Src {
  Body *s;
  uint8_t b[1024];
  int n = 0, i = 0;
  Src(Body &c) : s(&c) {}
  void use(Body &c) { s = &c; n = i = 0; }      /* the same picture again, from its first byte */
  bool fill()
  {
    i = 0;
    n = s->read(b, sizeof b);
    return n > 0;
  }
  int get() { return i < n || fill() ? b[i++] : -1; }
  size_t read(uint8_t *p, size_t k)
  {
    size_t d = 0;
    while (d < k) {
      if (i >= n && !fill()) break;
      size_t m = min(k - d, (size_t)(n - i));
      if (p) memcpy(p + d, b + i, m);
      i += m; d += m;
    }
    return d;
  }
  uint32_t be32() { uint8_t t[4] = {}; read(t, 4); return t[0] << 24 | t[1] << 16 | t[2] << 8 | t[3]; }
  int le16() { int a = get(), c = get(); return a < 0 || c < 0 ? -1 : a | c << 8; }
};

/* ---------------------------------------------------------------- output: box-filter down to size, dither, X-Bitmap text */
struct Sink {
  Conn &c;
  int w = 0, h = 0, W = 0, H = 0, y = 0, oy = 0, col = 0;        /* w x h rows come in, W x H go out */
  uint32_t *sum = nullptr;
  uint16_t *cnt = nullptr;
  uint8_t *last = nullptr;              /* the row before, when rows are spread to more rows */
  int16_t *e[2] = {};
  char out[1024];
  int o = 0;
  bool ok = false;
  Sink(Conn &k) : c(k) {}
  ~Sink() { free(sum); free(cnt); free(last); for (auto p : e) free(p); }
  void flush() { if (o) c.write((uint8_t *)out, o); o = 0; }
  void put(const char *s) { while (*s) { if (o == sizeof out) flush(); out[o++] = *s++; } }
  bool begin(int iw, int ih, int natW = 0, int natH = 0)        /* nat: the picture's own size, when the rows are a reduced copy */
  {
    w = iw; h = ih;
    if (w < 1 || h < 1) return false;
    W = natW ? natW : w; H = natH ? natH : h;
    if (W > MAXW) { H = max(1, (int)((int64_t)H * MAXW / W)); W = MAXW; }
    if (H > MAXH) { W = max(1, (int)((int64_t)W * MAXH / H)); H = MAXH; }
    sum = (uint32_t *)calloc(W, 4);
    cnt = (uint16_t *)calloc(W, 2);
    for (auto &p : e) p = (int16_t *)calloc(W + 4, 2);
    if (!sum || !cnt || !e[0] || !e[1]) return false;
    char t[160];
    if (c.v11 && c.chunkAlloc()) {             /* see Conn::v11 in net.h; the proxy ends the chunks when the picture is done */
      c.print("HTTP/1.1 200 OK\r\nContent-Type: image/x-xbitmap\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n");
      c.chunks(true);
    } else c.print("HTTP/1.0 200 OK\r\nContent-Type: image/x-xbitmap\r\n\r\n");
    snprintf(t, sizeof t, "#define i_width %d\n#define i_height %d\nstatic char i_bits[] = {\n", W, H);
    put(t);
    return ok = true;
  }
  void line()           /* one finished output row */
  {
    static const char hx[] = "0123456789abcdef";
    int16_t *a = e[0], *b = e[1];
    int byte = 0;
    for (int x = 0; x < W; x++) {
      int v = (cnt[x] ? sum[x] / cnt[x] : 255) + a[x + 1], blk = v < 128, er = v - (blk ? 0 : 255);
      a[x + 2] += er * 7 / 16;                  /* Floyd-Steinberg: keeps detail in dark photos */
      b[x] += er * 3 / 16; b[x + 1] += er * 5 / 16; b[x + 2] += er / 16;
      if (blk) byte |= 1 << (x & 7);
      if ((x & 7) == 7 || x == W - 1) {
        char t[4];                              /* MacWeb reads bare hex just as well as 0x00, and it is half the bytes */
        int n = 0;
        if (byte > 15) t[n++] = hx[byte >> 4];
        t[n++] = hx[byte & 15];
        t[n++] = ++col == 24 ? '\n' : ' ';
        if (col == 24) col = 0;
        t[n] = 0;
        put(t);
        byte = 0;
      }
    }
    e[0] = b; e[1] = a;
    memset(a, 0, (W + 4) * 2);
    memset(sum, 0, W * 4);
    memset(cnt, 0, W * 2);
    oy++;
  }
  void row(const uint8_t *g)
  {
    if (!ok || y >= h) return;
    if (W > w) {                                /* wider than what came: each dot between its two neighbours (repeating columns shows as streaks) */
      for (int ox = 0; ox < W; ox++) {
        int p = max(0, (int)((int64_t)(2 * ox + 1) * w * 128 / W) - 128), x0 = p >> 8, f = p & 255;
        sum[ox] += x0 + 1 < w ? (g[x0] * (256 - f) + g[x0 + 1] * f) >> 8 : g[w - 1];
        cnt[ox]++;
      }
    } else for (int x = 0; x < w; x++) {
      int ox = W == w ? x : (int)((int64_t)x * W / w);
      sum[ox] += g[x]; cnt[ox]++;
    }
    y++;
    int ny = y >= h ? H : (int)((int64_t)y * H / h);
    if (ny <= oy) return;
    if (H > h) {                                /* taller than what came: the rows in between lead from the row before to this one */
      uint8_t *t = (uint8_t *)malloc(W);
      int n = ny - oy;
      if (t) for (int x = 0; x < W; x++) t[x] = cnt[x] ? sum[x] / cnt[x] : 255;
      for (int j = 1; oy < ny; j++) {
        if (t) for (int x = 0; x < W; x++) { sum[x] = last ? (last[x] * (n - j) + t[x] * j) / n : t[x]; cnt[x] = 1; }
        line();
      }
      free(last);
      last = t;
    } else line();
  }
  void end()
  {
    if (!ok) return;
    while (oy < H) line();
    put("};\n");
    flush();
  }
};

static void crossedBox(Conn &to, int w, int h)
{
  Sink s(to);
  if (w < 8 || h < 8) w = h = 32;
  if (w > MAXW) { h = max(8, h * MAXW / w); w = MAXW; }
  if (h > 400) h = 400;
  uint8_t *g = (uint8_t *)malloc(w);
  if (g && s.begin(w, h)) {
    for (int y = 0; y < h; y++) {
      memset(g, y == 0 || y == h - 1 ? 0 : 255, w);
      g[0] = g[w - 1] = 0;
      g[y * (w - 1) / (h - 1)] = g[(h - 1 - y) * (w - 1) / (h - 1)] = 0;
      s.row(g);
    }
    s.end();
  }
  free(g);
}

void noPicture(Conn &to) { crossedBox(to, 32, 32); }

void testCard(Conn &to, int w, int h)
{
  Sink s(to);
  uint8_t *g = (uint8_t *)malloc(w);
  if (g && s.begin(w, h)) {
    for (int y = 0; y < h; y++) {
      for (int x = 0; x < w; x++) {
        int dx = x - w / 2, dy = (y - h / 2) * w / h;
        g[x] = y < 4 || y >= h - 4 || x < 4 || x >= w - 4 ? 0 : dx * dx + dy * dy < w * w / 9 ? 255 - x * 255 / w : x * 255 / w;
      }
      s.row(g);
    }
    s.end();
  }
  free(g);
}

static inline uint8_t lum(int r, int g, int b) { return (77 * r + 150 * g + 29 * b) >> 8; }

/* ---------------------------------------------------------------- GIF, first frame
 * Interlaced files give their rows in four sweeps over the whole picture. A grey copy at the output size is kept, of one
 * band of rows at a time: as many rows as the free memory holds, 16 greys (half a byte) for each dot, which is more
 * than the black-and-white dots show. Every further band is one more fetch of the file. */
static char resText[40];                /* a result with a number in it (one picture at a time, see proxy.cpp) */
static const char *fetched(int n)
{
  if (n < 2) return "ok";
  snprintf(resText, sizeof resText, "ok, %d fetches", n);
  return resText;
}

static const char *gif(Src &in, Conn &to, int &w, int &h, Again *again)
{
  struct T { uint16_t pre[4096]; uint8_t suf[4096], st[4097]; };
  static const uint8_t st0[] = { 0, 4, 2, 1 }, inc[] = { 8, 8, 4, 2 };
  Sink s(to);
  T *t = nullptr;
  uint8_t *g = nullptr, *full = nullptr;
  int bw = 0, bh = 0, rb = 0, band = 0, d0 = 0, fetch = 0;      /* the copy is bw x bh in all (rb bytes a row), rows d0 .. d0 + band - 1 of it are in `full` */
  auto once = [&]() -> const char * {                   /* one run through the file; nullptr = it went through */
    uint8_t hd[13], pal[256];
    if (in.read(hd, 13) != 13 || memcmp(hd, "GIF8", 4)) return "not a GIF";
    int gw = hd[6] | hd[7] << 8, gh = hd[8] | hd[9] << 8;
    auto palette = [&](int n) { for (int i = 0; i < 256; i++) pal[i] = 255; for (int i = 0; i < n; i++) { uint8_t c[3] = {}; in.read(c, 3); pal[i] = lum(c[0], c[1], c[2]); } };
    if (hd[10] & 0x80) palette(2 << (hd[10] & 7));
    int trans = -1;
    for (;;) {
      int c = in.get();
      if (c == 0x21) {
        int l = in.get(), n;
        if (l == 0xf9) { in.get(); int f = in.get(); in.le16(); int tr = in.get(); if (f & 1) trans = tr; }
        while ((n = in.get()) > 0) in.read(nullptr, n);
      } else if (c == 0x2c) break;
      else return "GIF without a picture";
    }
    int fx = in.le16(), fy = in.le16(), fw = in.le16(), fh = in.le16(), fl = in.get();
    if (fl < 0 || fw < 1 || fh < 1 || fw > 4000) return "bad GIF frame";
    if (gw < 1 || gh < 1 || gw > 4000) { gw = fw; gh = fh; }
    if (fetch && (gw != w || gh != h)) return "another picture";
    w = gw; h = gh;
    if (fl & 0x80) palette(2 << (fl & 7));
    if (trans >= 0) pal[trans] = 255;
    bool il = fl & 0x40;
    int mc = in.get();
    if (mc < 1 || mc > 11) return "bad GIF data";
    if (fetch && il != (full != nullptr)) return "another picture";
    if (!fetch) {
      t = (T *)malloc(sizeof(T));
      g = (uint8_t *)malloc(w);
      if (!t || !g) return "no memory";
      bw = w; bh = h;
      if (il) {
        if (bw > MAXW) { bh = max(1, (int)((int64_t)bh * MAXW / bw)); bw = MAXW; }
        if (bh > MAXH) { bw = max(1, (int)((int64_t)bw * MAXH / bh)); bh = MAXH; }
        /* The copy at full size if six fetches do it (GIFs are often drawings and lettering: sharpness counts). Else
         * smaller in steps of a tenth, down to six tenths, until six do; then up to MAXPASS fetches; then smaller
         * still. Without a way to fetch again: as small as one fetch takes. The copy is spread back to full size. */
        int room = (int)esp_get_free_heap_size() - BAND_RESERVE, w0 = bw, h0 = bh, most = again ? MAXPASS : 1;
        for (int tenths = 10;; tenths--) {
          if (!tenths) return "no memory";
          bw = max(1, w0 * tenths / 10); bh = max(1, h0 * tenths / 10);
          rb = (bw + 1) / 2;
          band = min(bh, room / rb);
          if (band > 0 && (bh + band - 1) / band <= (tenths > 6 ? min(most, 6) : most)) break;
        }
        if (!(full = (uint8_t *)malloc(rb * band))) return "no memory";
      }
      if (!s.begin(bw, bh, il ? w : 0, il ? h : 0)) return "no memory";        /* a reduced copy is spread to the picture's own size */
    }
    if (full) memset(full, 255, rb * band);
    memset(g, 255, w);
    if (!il) for (int i = 0; i < fy && i < h; i++) s.row(g);
    int clr = 1 << mc, size = mc + 1, next = clr + 2, prev = -1, first = 0, x = 0, ry = 0, pass = 0, rows = 0, blk = 0;
    uint32_t acc = 0; int nb = 0;
    bool stop = false;
    for (int i = 0; i < clr; i++) { t->pre[i] = 0xffff; t->suf[i] = i; }
    auto pixel = [&](uint8_t v) {
      if (fx + x < w) g[fx + x] = v == trans ? 255 : pal[v];
      if (++x < fw) return;
      x = 0; rows++;
      if (!il) s.row(g);
      else {
        int yy = fy + ry;
        if (yy < h) {
          int d = (int)((int64_t)yy * bh / h) - d0;
          if (d >= 0 && d < band) for (int k = 0; k < bw; k++) {
            uint8_t &q = full[d * rb + (k >> 1)], v = g[(int)((int64_t)k * w / bw)] >> 4;
            q = k & 1 ? (q & 0x0f) | v << 4 : (q & 0xf0) | v;
          }
          else if (d >= band && pass == 3) stop = true;         /* the last sweep is past this band: nothing more for it */
        }
        ry += inc[pass];
        while (ry >= fh && pass < 3) ry = st0[++pass];
      }
    };
    while (rows < fh && !stop) {
      while (nb < size) {
        if (!blk) { blk = in.get(); if (blk <= 0) goto out; }
        int c = in.get();
        if (c < 0) goto out;
        blk--; acc |= (uint32_t)c << nb; nb += 8;
      }
      {
        int code = acc & ((1 << size) - 1);
        acc >>= size; nb -= size;
        if (code == clr) { size = mc + 1; next = clr + 2; prev = -1; continue; }
        if (code == clr + 1) break;
        int c = code, sp = 0;
        if (prev < 0) { if (code >= clr) break; first = code; pixel(code); prev = code; continue; }
        if (code > next || (code == next && next > 4095)) break;
        if (code == next) { t->st[sp++] = first; c = prev; }
        while (c >= clr && sp < 4096) { t->st[sp++] = t->suf[c]; c = t->pre[c]; }
        first = t->suf[c];
        t->st[sp++] = first;
        while (sp && rows < fh && !stop) pixel(t->st[--sp]);
        if (next < 4096) { t->pre[next] = prev; t->suf[next] = first; if (++next == 1 << size && size < 12) size++; }
        prev = code;
      }
    }
out:
    if (il) for (int i = 0; i < band && d0 + i < bh; i++) {         /* g is free now: the row at a byte a dot again */
      for (int k = 0; k < bw; k++) g[k] = (full[i * rb + (k >> 1)] >> (k & 1 ? 4 : 0) & 15) * 17;
      s.row(g);
    }
    return nullptr;
  };
  const char *res = nullptr;
  bool cut = false;
  for (;;) {
    const char *e = once();
    if (e) { if (!fetch) res = e; else cut = true; break; }     /* a later fetch failed: what is drawn stays, the rest is white */
    fetch++;
    if (!full || (d0 += band) >= bh) break;
    Body *b = again ? again->open() : nullptr;
    if (!b) { cut = true; break; }
    in.use(*b);
    wait_ms(0);
  }
  if (!res) { s.end(); res = cut ? "ok (cut short)" : fetched(fetch); }
  free(t); free(g); free(full);
  return res;
}

/* ---------------------------------------------------------------- JPEG, baseline and progressive
 * Only the brightness is decoded, and of each 8 x 8 block only the k x k lowest frequencies that the output size asks for.
 * Progressive files come in passes over the whole picture, so their numbers are kept, squeezed to a byte each. Later passes that only add
 * precision are skipped: they do not show in black and white.
 * The numbers are kept for one band of block rows at a time, as many as the free memory holds. When that is not the
 * whole picture, the file is fetched again for each further band (Again): everything before the band still has to be
 * read to find the place, what comes after it in a pass is skipped. Until 2026-12-23 the whole picture had to fit, and
 * k went down until it did: a large photo came out at a quarter or an eighth of its width. */
static const uint8_t zz[64] = { 0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
  35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

struct Jpeg {
  struct Huff { int32_t maxc[18]; int16_t val[17]; uint16_t minc[17]; uint8_t v[256]; } hf[2][4];
  Src &in;
  uint16_t q[4][64];
  int W = 0, H = 0, nc = 0, hm = 1, vm = 1, ri = 0, k = 0, maxz = 0, nrow = 0, bw = 0, mcux = 0, mcuy = 0;
  int full = 0, y0 = 0;                 /* block rows in all; the rows held are y0 .. y0 + nrow - 1 */
  Again *again = nullptr;
  struct Comp { int id, h, v, tq, pred; } c[4];
  uint32_t acc = 0;
  int nb = 0, marker = 0, eob = 0;
  bool prog = false, hit = false;       /* hit: ran into a marker or the end, only zeros from here */
  int8_t **row = nullptr;               /* per block row: bw * (2 bytes DC + k * k - 1 bytes AC) */
  uint8_t al[64];
  int16_t cs[8][8];
  Jpeg(Src &i, Again *a) : in(i), again(a) { memset(hf, 0, sizeof hf); memset(q, 0, sizeof q); memset(al, 0, sizeof al); }
  ~Jpeg() { if (row) for (int i = 0; i < nrow; i++) free(row[i]); free(row); }

  int oneBit()
  {
    if (!nb) {
      int b = hit ? 0 : in.get();
      if (b < 0) { hit = true; marker = 0xd9; b = 0; }
      if (b == 0xff) {
        int m;
        while ((m = in.get()) == 0xff) {}
        if (m) { marker = m < 0 ? 0xd9 : m; hit = true; b = 0; }
      }
      acc = b; nb = 8;
    }
    return acc >> --nb & 1;
  }
  int bits(int n) { int v = 0; while (n--) v = v << 1 | oneBit(); return v; }
  int ext(int n) { if (!n) return 0; int v = bits(n); return v < 1 << (n - 1) ? v - (1 << n) + 1 : v; }
  int sym(const Huff &h)
  {
    int code = 0;
    for (int l = 1; l <= 16; l++) {
      code = code << 1 | oneBit();
      if (code < h.maxc[l]) return h.v[(h.val[l] + code - h.minc[l]) & 255];
    }
    hit = true;
    return 0;
  }
  static int8_t squeeze(int v) { int a = abs(v); a = a < 96 ? a : min(127, 96 + (a - 96) / 30); return v < 0 ? -a : a; }
  static int unsqueeze(int v) { int a = abs(v); a = a < 96 ? a : 96 + (a - 96) * 30 + 15; return v < 0 ? -a : a; }

  bool grid()                            /* after the frame header: choose k and get memory */
  {
    mcux = (W + 8 * hm - 1) / (8 * hm); mcuy = (H + 8 * vm - 1) / (8 * vm);
    bw = mcux * c[0].h;
    full = mcuy * c[0].v;
    int lw = (W * c[0].h + hm - 1) / hm, room = (int)esp_get_free_heap_size() - (prog ? BAND_RESERVE : 40000);
    if (!prog) {                        /* one row of blocks at a time, drawn as it comes */
      nrow = c[0].v;
      for (k = 1; k < 8 && lw * k / 8 < min(lw, MAXW); k *= 2) {}
      while (k > 1 && nrow * (bw * (k * k + 1) + 20) > room) k = k == 4 ? 3 : k == 3 ? 2 : k == 2 ? 1 : 4;
      if (nrow * (bw * (k * k + 1) + 20) > room) return false;
    } else {
      /* Memory goes with k x k, and every band beyond the first is one more fetch of the whole file. kf is the smallest k
       * that gives every dot of the output its own value, km the smallest that still gives every second one (the rows
       * are spread to the output width; dithered to black and white, a picture decoded at half the width scored the
       * same against its original as one decoded in full, bench 2026-12-23). Between the two, the k with the fewest
       * fetches is taken, the larger one where two need the same. Below km: down to two fifths of the dots when that
       * halves a number of fetches above six (a large photo on the notebook, Bluetooth on: twelve fetches of 2 s each),
       * and as far as it takes when there are more than MAXPASS fetches or no way to fetch again at all. */
      int want = min(lw, MAXW), kf, km, most = again ? MAXPASS : 1;
      for (kf = 1; kf < 8 && lw * kf / 8 < want; kf++) {}
      for (km = 1; km < kf && lw * km * 2 / 8 < want; km++) {}
      auto rowsFor = [&](int kk) { return min(full, room / (bw * (kk * kk + 1) + 20) / c[0].v * c[0].v); };
      auto fetches = [&](int kk) { int r = rowsFor(kk); return r < c[0].v ? 9999 : (full + r - 1) / r; };
      int best = fetches(k = km);
      for (int kk = km + 1; kk <= kf; kk++) if (fetches(kk) <= best) { best = fetches(kk); k = kk; }
      if (best > 6) for (int kk = km - 1; kk >= 1 && lw * kk * 5 / 8 >= want * 2; kk--) if (fetches(kk) * 2 <= best) { best = fetches(kk); k = kk; break; }
      while (best > most && k > 1) best = fetches(--k);
      if (best > most) return false;
      nrow = rowsFor(k);
    }
    maxz = 0;
    for (int i = 0; i < 64; i++) if ((zz[i] & 7) < k && zz[i] >> 3 < k) maxz = i;
    for (int x = 0; x < k; x++) for (int u = 0; u < k; u++) cs[x][u] = (int16_t)lrintf(4096 * (u ? 1 : 0.70710678f) * cosf((2 * x + 1) * u * 3.14159265f / (2 * k)));
    row = (int8_t **)calloc(nrow, sizeof *row);
    if (!row) return false;
    for (int i = 0; i < nrow; i++) if (!(row[i] = (int8_t *)calloc(bw, k * k + 1))) return false;
    return true;
  }
  int8_t *block(int x, int y) { y -= y0; return x < bw && y >= 0 && y < nrow ? row[y] + x * (k * k + 1) : nullptr; }
  void skipScan()                       /* to the next marker that is not a restart: the rest of this pass is not wanted */
  {
    if (marker >= 0xd0 && marker <= 0xd7) marker = 0;
    while (!marker) {
      int b;
      while ((b = in.get()) >= 0 && b != 0xff) {}
      while (b >= 0 && (b = in.get()) == 0xff) {}
      if (b < 0) marker = 0xd9; else if (b && (b < 0xd0 || b > 0xd7)) marker = b;
    }
  }
  void store(int8_t *b, int z, int v)
  {
    int p = zz[z], u = p & 7, w = p >> 3;
    if (b && u < k && w < k) b[1 + w * k + u] = squeeze(v);
  }
  void rowOut(Sink &s, int y)
  {
    uint8_t *g = (uint8_t *)malloc(bw * k * k);
    if (!g) return;
    for (int bx = 0; bx < bw; bx++) {
      int8_t *b = block(bx, y0 + y);
      int32_t f[64], t[64];
      const uint16_t *qt = q[c[0].tq];
      memset(f, 0, sizeof f);
      for (int z = 0; z <= maxz; z++) {
        int u = zz[z] & 7, w = zz[z] >> 3;
        if (u >= k || w >= k) continue;
        int v = z ? unsqueeze(b[1 + w * k + u]) : (int16_t)((uint8_t)b[0] | (uint8_t)b[1] << 8);
        f[w * k + u] = v * (1 << al[z]) * qt[z];
      }
      for (int w = 0; w < k; w++) for (int x = 0; x < k; x++) { int32_t a = 0; for (int u = 0; u < k; u++) a += f[w * k + u] * cs[x][u] >> 4; t[w * k + x] = a >> 4; }
      for (int x = 0; x < k; x++) for (int r = 0; r < k; r++) {
        int32_t a = 0;
        for (int w = 0; w < k; w++) a += (t[w * k + x] >> 2) * cs[r][w] >> 2;
        g[r * bw * k + bx * k + x] = constrain(128 + (a >> 14), 0, 255);        /* 4096 x 4096 from cs, less the shifts above, and the 1/4 of the formula */
      }
    }
    for (int r = 0; r < k; r++) s.row(g + r * bw * k);
    free(g);
  }
  void dcPut(int8_t *b, int v) { if (b) { b[0] = (int8_t)(v & 255); b[1] = (int8_t)(v >> 8); } }
  void whole(Comp &m, const Huff &hd, const Huff &ha, int8_t *b)        /* a baseline block */
  {
    m.pred += ext(sym(hd) & 15);
    dcPut(b, m.pred);
    for (int i = 1; i < 64; i++) {
      int rs = sym(ha), s = rs & 15;
      if (!s) { if (rs != 0xf0) break; i += 15; continue; }
      i += rs >> 4;
      int v = ext(s);
      if (i < 64) store(b, i, v);
    }
  }
  bool restart()
  {
    nb = 0; eob = 0;
    for (auto &m : c) m.pred = 0;
    if (!hit) { int b; while ((b = in.get()) >= 0) if (b == 0xff) { while ((b = in.get()) == 0xff) {} if (b) { marker = b; break; } } if (b < 0) return false; }
    if (marker < 0xd0 || marker > 0xd7) { hit = true; return false; }
    marker = 0; hit = false;
    return true;
  }
  /* One run through the file. Baseline: draws as it goes and returns the result. Progressive: fills the band's rows and
   * returns nullptr when it has what it needs; the caller draws them. Anything else returned is an error. */
  const char *once(Sink &s, int &w, int &h, bool &frame)
  {
    bool gotDc = false, partial = false;
    int upTo = 0;
    marker = 0; hit = false; nb = 0; eob = 0;
    if (in.get() != 0xff || in.get() != 0xd8) return "not a JPEG";
    for (;;) {
      int m = marker;
      marker = 0;
      if (!m) {
        int b;
        while ((b = in.get()) >= 0 && b != 0xff) {}
        while (b >= 0 && (b = in.get()) == 0xff) {}
        if (b < 0) break;
        m = b;
      }
      if (m == 0xd9) break;
      if (!m || m == 1 || (m >= 0xd0 && m <= 0xd8)) continue;
      int len = in.get() << 8; len |= in.get(); len -= 2;
      if (len < 0) break;
      if (m == 0xdb) {
        while (len > 64) { int t = in.get(), wd = t >> 4 ? 2 : 1; for (int i = 0; i < 64; i++) { int v = in.get(); if (wd == 2) v = v << 8 | in.get(); q[t & 3][i] = v; } len -= 1 + 64 * wd; }
      } else if (m == 0xc4) {
        while (len > 16) {
          int t = in.get(), n = 0, code = 0;
          Huff &x = hf[t >> 4 & 1][t & 3];
          uint8_t cnt[17];
          in.read(cnt + 1, 16);
          for (int l = 1; l <= 16; l++) { x.val[l] = n; x.minc[l] = code; code += cnt[l]; n += cnt[l]; x.maxc[l] = cnt[l] ? code : 0; code <<= 1; }
          if (n > 256) return "bad JPEG table";
          in.read(x.v, n);
          len -= 17 + n;
        }
      } else if (m == 0xdd) { ri = in.get() << 8; ri |= in.get(); len -= 2; }
      else if (m >= 0xc0 && m <= 0xc2) {
        uint8_t f[6];
        in.read(f, 6); len -= 6;
        if (frame) {                    /* a later fetch: it has to be the same picture */
          if ((m == 0xc2) != prog || (f[1] << 8 | f[2]) != H || (f[3] << 8 | f[4]) != W) return "another picture";
        } else {
          prog = m == 0xc2; H = f[1] << 8 | f[2]; W = f[3] << 8 | f[4]; nc = f[5];
          w = W; h = H;
          if (f[0] != 8 || W < 1 || H < 1 || nc < 1 || nc > 4) return "unusual JPEG";
          for (int i = 0; i < nc; i++) {
            uint8_t t[3];
            in.read(t, 3); len -= 3;
            c[i] = { t[0], t[1] >> 4, t[1] & 15, t[2] & 3, 0 };
            if (c[i].h < 1 || c[i].h > 4 || c[i].v < 1 || c[i].v > 4) return "bad JPEG";
          }
          if (nc == 1) c[0].h = c[0].v = 1;
          for (int i = 0; i < nc; i++) { hm = max(hm, c[i].h); vm = max(vm, c[i].v); }
          if (!grid()) return "JPEG too big";
          frame = true;
        }
      } else if (m >= 0xc3 && m <= 0xcf) return "rare kind of JPEG";
      else if (m == 0xda) {
        if (!frame) return "bad JPEG";
        int n = in.get(), ci[4] = {}, td[4] = {}, ta[4] = {}, yi = -1;
        if (n < 1 || n > 4) return "bad JPEG";
        for (int i = 0; i < n; i++) { int id = in.get(), t = in.get(); for (int j = 0; j < nc; j++) if (c[j].id == id) ci[i] = j; td[i] = t >> 4 & 3; ta[i] = t & 3; if (!ci[i]) yi = i; }
        int ss = in.get(), se = in.get(), a = in.get(), ah = a >> 4 & 15, alow = a & 15;
        len -= 4 + 2 * n;
        if (len > 0) in.read(nullptr, len);
        nb = 0; eob = 0; hit = false;
        for (auto &x : c) x.pred = 0;
        if (yi < 0 || ah || (prog && ss > maxz)) { skipScan(); continue; }
        int lw = (W * c[0].h + hm - 1) / hm, lh = (H * c[0].v + vm - 1) / vm;
        int mx = n > 1 ? mcux : (lw + 7) / 8, my = n > 1 ? mcuy : (lh + 7) / 8, left = ri;
        if (prog) for (int z = ss; z <= se && z < 64; z++) al[z] = alow;
        if (!prog && !s.begin((lw * k + 7) / 8, (lh * k + 7) / 8, W, H)) return "no memory";
        for (int y = 0; y < my; y++) {
          if (prog && (n > 1 ? y * c[0].v : y) >= y0 + nrow) { skipScan(); break; }     /* past the band */
          if (!prog && (n > 1 || !(y % nrow))) for (int i = 0; i < nrow; i++) memset(row[i], 0, bw * (k * k + 1));
          for (int x = 0; x < mx; x++) {
            if (ri && !left) { if (!restart()) partial = true; left = ri; }
            left--;
            for (int i = 0; i < n; i++) {
              Comp &p = c[ci[i]];
              for (int v = 0; v < (n > 1 ? p.v : 1); v++) for (int u = 0; u < (n > 1 ? p.h : 1); u++) {
                int8_t *b = i != yi ? nullptr : n > 1 ? block(x * p.h + u, prog ? y * p.v + v : v) : block(x, prog ? y : y % nrow);
                if (!prog) whole(p, hf[0][td[i]], hf[1][ta[i]], b);
                else if (!ss) { p.pred += ext(sym(hf[0][td[i]]) & 15); dcPut(b, p.pred); }
                else if (eob) eob--;
                else for (int z = ss; z <= se; z++) {
                  int rs = sym(hf[1][ta[i]]), r = rs >> 4, sz = rs & 15;
                  if (!sz) { if (r < 15) { eob = (1 << r) - 1 + bits(r); break; } z += 15; continue; }
                  z += r;
                  int val = ext(sz);
                  if (z < 64) store(b, z, val);
                }
              }
            }
          }
          if (hit && y < my - 1) partial = true;
          if (!prog && (n > 1 || y % nrow == nrow - 1 || y == my - 1)) for (int i = 0; i < nrow; i++) rowOut(s, i);
          if (partial && hit && marker == 0xd9) break;
          wait_ms(0);
        }
        if (!prog) { s.end(); return partial ? "ok (cut short)" : "ok"; }
        if (!ss) gotDc = true; else if (ss <= upTo + 1) upTo = max(upTo, se);
        if (gotDc && upTo >= maxz) break;                       /* enough: the rest only adds what will not show */
        continue;
      }
      if (len > 0) in.read(nullptr, len);
    }
    return frame && gotDc ? nullptr : "bad JPEG";
  }
  const char *run(Conn &to, int &w, int &h)
  {
    Sink s(to);
    bool frame = false, cut = false;
    int fetch = 0;
    for (;;) {
      const char *e = once(s, w, h, frame);
      if (e && (!fetch || !strncmp(e, "ok", 2))) return e;      /* baseline is finished here; an error before anything was drawn */
      if (e) { cut = true; break; }                             /* a later fetch failed: what is drawn stays, the rest is white */
      if (!fetch++) {
        int lw = (W * c[0].h + hm - 1) / hm, lh = (H * c[0].v + vm - 1) / vm;
        if (!s.begin((lw * k + 7) / 8, (lh * k + 7) / 8, W, H)) return "no memory";
      }
      for (int y = 0; y < nrow && y0 + y < full; y++) { rowOut(s, y); wait_ms(0); }
      if ((y0 += nrow) >= full) break;
      Body *b = again ? again->open() : nullptr;
      if (!b) { cut = true; break; }
      in.use(*b);
      for (int i = 0; i < nrow; i++) memset(row[i], 0, bw * (k * k + 1));
    }
    s.end();
    return cut ? "ok (cut short)" : fetched(fetch);
  }
};

static const char *jpeg(Src &in, Conn &to, int &w, int &h, Again *again)
{
  Jpeg *j = new (std::nothrow) Jpeg(in, again);
  if (!j) return "no memory";
  const char *r = j->run(to, w, h);
  delete j;
  return r;
}

/* ---------------------------------------------------------------- PNG, unzip code in the chip's ROM */
static const char *png(Src &in, Conn &to, int &w, int &h)
{
  uint8_t sg[8], hd[13], pal[256];
  if (in.read(sg, 8) != 8 || memcmp(sg + 1, "PNG", 3)) return "not a PNG";
  if (in.be32() != 13) return "bad PNG";
  in.be32(); in.read(hd, 13); in.be32();
  w = hd[0] << 24 | hd[1] << 16 | hd[2] << 8 | hd[3]; h = hd[4] << 24 | hd[5] << 16 | hd[6] << 8 | hd[7];
  int bd = hd[8], ct = hd[9], ch = ct == 2 ? 3 : ct == 4 ? 2 : ct == 6 ? 4 : 1;
  if (w < 1 || h < 1 || w > 4000) return "PNG too wide";
  if (hd[12]) return "interlaced PNG";
  int bpp = max(1, bd * ch / 8), rb = (w * bd * ch + 7) / 8;
  memset(pal, 255, sizeof pal);
  Sink s(to);
  tinfl_decompressor *z = (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor));
  uint8_t *dict = (uint8_t *)malloc(TINFL_LZ_DICT_SIZE), *cur = (uint8_t *)calloc(rb + 1, 1), *prv = (uint8_t *)calloc(rb + 1, 1), *g = (uint8_t *)malloc(w), ib[512];
  const char *res = "no memory";
  if (!z || !dict || !cur || !prv || !g) goto out;
  tinfl_init(z);
  {
    size_t dp = 0, have = 0, pos = 0;
    uint32_t left = 0;
    int rn = 0, y = 0;
    bool begun = false;
    res = "cut short";
    while (y < h) {
      if (!have) {              /* next compressed bytes, across IDAT chunks */
        while (!left) {
          uint32_t n = in.be32();
          uint8_t ty[4];
          if (in.read(ty, 4) != 4 || !memcmp(ty, "IEND", 4)) goto done;
          if (!memcmp(ty, "IDAT", 4)) { left = n; if (!n) in.be32(); continue; }
          if (!memcmp(ty, "PLTE", 4)) { for (uint32_t i = 0; i < n / 3 && i < 256; i++) { uint8_t c[3]; in.read(c, 3); pal[i] = lum(c[0], c[1], c[2]); } in.be32(); continue; }
          if (!memcmp(ty, "tRNS", 4) && ct == 3) { for (uint32_t i = 0; i < n && i < 256; i++) { int a = in.get(); pal[i] = 255 - (255 - pal[i]) * max(a, 0) / 255; } in.be32(); continue; }
          in.read(nullptr, n + 4);
        }
        have = in.read(ib, min((size_t)left, sizeof ib));
        if (!have) goto done;
        pos = 0; left -= have;
        if (!left) in.be32();
      }
      if (!begun) { begun = true; if (!s.begin(w, h)) { res = "no memory"; goto out; } }
      size_t ni = have, no = TINFL_LZ_DICT_SIZE - dp;
      tinfl_status st = tinfl_decompress(z, ib + pos, &ni, dict, dict + dp, &no, TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_HAS_MORE_INPUT);
      pos += ni; have -= ni;
      for (size_t i = 0; i < no && y < h; i++) {
        cur[rn++] = dict[dp + i];
        if (rn <= rb) continue;
        uint8_t *c = cur + 1, *p = prv + 1;
        switch (cur[0]) {
        case 1: for (int x = bpp; x < rb; x++) c[x] += c[x - bpp]; break;
        case 2: for (int x = 0; x < rb; x++) c[x] += p[x]; break;
        case 3: for (int x = 0; x < rb; x++) c[x] += ((x >= bpp ? c[x - bpp] : 0) + p[x]) >> 1; break;
        case 4: for (int x = 0; x < rb; x++) {
            int a = x >= bpp ? c[x - bpp] : 0, b = p[x], q = x >= bpp ? p[x - bpp] : 0, pa = abs(b - q), pb = abs(a - q), pc = abs(a + b - 2 * q);
            c[x] += pa <= pb && pa <= pc ? a : pb <= pc ? b : q;
          } break;
        }
        for (int x = 0; x < w; x++) {
          if (bd < 8) { int v = c[x * bd >> 3] >> (8 - bd - (x * bd & 7)) & ((1 << bd) - 1); g[x] = ct == 3 ? pal[v] : v * 255 / ((1 << bd) - 1); continue; }
          const uint8_t *q = c + x * bpp;
          int k = bd / 8, v = ct == 3 ? pal[*q] : ct == 2 || ct == 6 ? lum(q[0], q[k], q[2 * k]) : *q;
          if (ct == 4 || ct == 6) { int al = q[(ch - 1) * k]; v = 255 - (255 - v) * al / 255; }
          g[x] = v;
        }
        s.row(g);
        y++; rn = 0;
        uint8_t *sw = cur; cur = prv; prv = sw;
      }
      dp = (dp + no) & (TINFL_LZ_DICT_SIZE - 1);
      if (st < 0 || (st == TINFL_STATUS_DONE && y < h)) goto done;
    }
    res = "ok";
done:
    if (begun) { s.end(); if (strcmp(res, "ok")) res = "ok (cut short)"; } else res = "PNG without a picture";
  }
out:
  free(z); free(dict); free(cur); free(prv); free(g);
  return res;
}

const char *imageToXbm(Body &from, Conn &to, const char *type, Again *again)
{
  Src *in = new Src(from);
  int w = 0, h = 0;
  if (in->fill()) {}
  in->i = 0;
  const char *r = "unknown kind";       /* go by the first bytes, not by what the server claims */
  if (in->n > 3) {
    if (in->b[0] == 'G') r = gif(*in, to, w, h, again);
    else if (in->b[0] == 0xff) r = jpeg(*in, to, w, h, again);
    else if (in->b[0] == 0x89) r = png(*in, to, w, h);
  } else r = "empty";
  if (strncmp(r, "ok", 2)) crossedBox(to, w, h);
  delete in;
  return r;
}
