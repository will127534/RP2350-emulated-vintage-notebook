// imgtest <picture> <out.xbm> [free heap in bytes, default 2000000] [1 = no fetching again]
// The modem's picture converter (idf/main/image.cpp) on a computer. The output is the whole reply the Mac would get
// (HTTP header, then the X-Bitmap). Prints the result text, how often the file was opened and the most memory taken.
// Build: copy this folder's files and idf/main/image.cpp, image.h into one folder t, then g++ -O2 -I t -o imgtest t/imgtest.cpp
#include "image.cpp"
long h_heap, h_now, h_peak;
struct FileAgain : Again {
  const char *name; Conn c; Body *b = nullptr; int opens = 1;
  FileAgain(const char *n) : name(n) {}
  Body *open() override { delete b; if (c.f) fclose(c.f); c.f = fopen(name, "rb"); opens++; return c.f ? (b = new Body(c, false)) : nullptr; }
};
int main(int n, char **a)
{
  if (n < 3) return 2;
  h_heap = n > 3 ? atol(a[3]) : 2000000;
  Conn i, o;
  i.f = fopen(a[1], "rb"); o.f = fopen(a[2], "wb");
  if (!i.f || !o.f) return 1;
  Body b(i, false);
  FileAgain again(a[1]);
  const char *r = imageToXbm(b, o, "x", n > 4 && a[4][0] == '1' ? nullptr : &again);
  printf("%s | opened %d times | most memory %ld of %ld | still taken %ld\n", r, again.opens, h_peak, h_heap, h_now);
  fclose(o.f);
  return 0;
}
