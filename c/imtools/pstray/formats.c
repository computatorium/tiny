#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#elif defined(__linux__)
#define _GNU_SOURCE
#endif
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "formats.h"
#include "../common/filter_process.h"
#include "../common/image_formats.h"

_Static_assert(IMTOOLS_FMT_COUNT <= 32, "format mask is too small");

uint32_t pstray_writers(void) {
  FilterInput input[2] = {0};
  char *argv[] = {"pst", "--formats", NULL};
  uint8_t *bytes;
  size_t size;
  if (!imtools_filter(input, argv, &bytes, &size, 4096, 15000, false))
    return 0;
  uint32_t mask = 0;
  for (char *p = (char *)bytes; *p;) {
    p += strspn(p, " \t\r\n");
    char *end = p + strcspn(p, " \t\r\n");
    bool more = *end != 0;
    *end = 0;
    int id = imtools_format_from_name(p);
    if (id >= 0)
      mask |= UINT32_C(1) << id;
    p = end + more;
  }
  free(bytes);
  return mask;
}
