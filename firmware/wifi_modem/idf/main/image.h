#pragma once
#include "net.h"
#define MAXW 560                /* the text width of MacWeb's window at 800 x 600 */
/* The body of a web reply: undoes chunked transfer, waits for slow servers. */
struct Body {
  Conn &s;
  bool chunked;
  long left = 0;                /* bytes to go in this chunk */
  bool end = false, first = true;
  Body(Conn &c, bool ch) : s(c), chunked(ch) {}
  int read(uint8_t *p, int n);  /* > 0 bytes, 0 = end */
private:
  int raw(uint8_t *p, int n);
};
/* The same picture once more from its first byte: for the kinds that deliver their rows out of order (progressive JPEG,
 * interlaced GIF). Those are decoded in horizontal bands, one fetch of the whole file for each band, so that the memory
 * needed goes with the band and not with the picture. open() ends the fetch before it; nullptr = the site did not give
 * the picture again. */
struct Again {
  virtual Body *open() = 0;
  virtual ~Again() {}
};
#define MAXPASS 12              /* most fetches of one picture; beyond that it is made smaller instead */
/* Any GIF / JPEG / PNG in, a dithered 1-bit X-Bitmap out, as a complete HTTP/1.0 reply. type: the Content-Type value.
 * Always answers something drawable: a crossed box when the picture cannot be decoded. Returns a short result text for the log.
 * Without `again` an out-of-order picture has to fit in memory in one piece and is made smaller until it does. */
const char *imageToXbm(Body &from, Conn &to, const char *type, Again *again = nullptr);
/* the crossed box, for a picture that never came */
void noPicture(Conn &to);
/* a grey test card through the same output path */
void testCard(Conn &to, int w, int h);
