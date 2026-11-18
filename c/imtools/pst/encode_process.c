#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#elif defined(__linux__)
#define _GNU_SOURCE
#endif
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "encode_process.h"
#include "../common/p6.h"
#include "../common/filter_process.h"

enum { PIXEL_LIMIT = 512u << 20, ENCODE_LIMIT = 1024u << 20, FORMATS_LIMIT = 32768 };

bool pst_im_encode(const char *ext, int quality, int w, int h, const uint8_t *rgb, uint8_t **bytes, size_t *size) {
  *bytes = NULL;
  *size = 0;
  char header[64], format[32], quality_arg[8];
  size_t pixels = 0;
  size_t header_size = imtools_p6_header(header, w, h, &pixels);
  if (!ext || !*ext || strlen(ext) + 2 > sizeof format || quality < 1 || quality > 100 || !rgb || !header_size ||
      pixels > PIXEL_LIMIT)
    return false;
  snprintf(format, sizeof format, ".%s", ext);
  snprintf(quality_arg, sizeof quality_arg, "%d", quality);
  FilterInput input[] = {{header, header_size}, {rgb, pixels}};
  char *argv[] = {"im", "--quality", quality_arg, "-", format, "-o", "-", NULL, NULL};
  if (quality == 100 && (!strcmp(ext, "jxl") || !strcmp(ext, "avif")))
    argv[7] = "--lossless";
  return imtools_filter(input, argv, bytes, size, ENCODE_LIMIT, 120000, true);
}

bool pst_im_formats(uint8_t **bytes, size_t *size) {
  FilterInput input[2] = {0};
  char *argv[] = {"im", "formats", "--write", NULL};
  return imtools_filter(input, argv, bytes, size, FORMATS_LIMIT, 5000, true);
}
