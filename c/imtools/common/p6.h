#ifndef IMTOOLS_P6_H
#define IMTOOLS_P6_H
#include <stdint.h>
#include <stdio.h>

static inline size_t imtools_p6_header(char header[64], int w, int h, size_t *pixels) {
  if (w <= 0 || h <= 0 || (size_t)w > SIZE_MAX / 3 / (size_t)h)
    return 0;
  *pixels = (size_t)w * (size_t)h * 3;
  int n = snprintf(header, 64, "P6\n%d %d\n255\n", w, h);
  return n > 0 && n < 64 ? (size_t)n : 0;
}
#endif
