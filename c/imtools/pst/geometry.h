#ifndef PST_GEOMETRY_H
#define PST_GEOMETRY_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  int x, y, w, h;
} Box;
typedef struct {
  int w, h;
  uint8_t *rgb;
} Image; // Rows contain packed RGB8 pixels from top to bottom.
typedef struct {
  int64_t id;
  Box r;
  int pixel_w, pixel_h; // Zero dimensions indicate an unknown capture size.
  char title[256];
} Win; // A zero width indicates unknown window geometry.

static inline int lo(int a, int b) { return a < b ? a : b; }
static inline int hi(int a, int b) { return a > b ? a : b; }

static inline Box unite(Box a, Box b) {
  int x = lo(a.x, b.x), y = lo(a.y, b.y);
  return (Box){x, y, hi(a.x + a.w, b.x + b.w) - x, hi(a.y + a.h, b.y + b.h) - y};
}

static inline Box meet(Box a, Box b) {
  int x = hi(a.x, b.x), y = hi(a.y, b.y);
  return (Box){x, y, lo(a.x + a.w, b.x + b.w) - x, lo(a.y + a.h, b.y + b.h) - y};
}

static inline bool empty(Box b) { return b.w <= 0 || b.h <= 0; }
static inline bool same(Box a, Box b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

#endif
