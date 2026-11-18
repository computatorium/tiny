#ifndef IMTOOLS_TERMINAL_H
#define IMTOOLS_TERMINAL_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

static inline bool imtools_terminal_stream(FILE *stream) {
#ifdef _WIN32
  return _isatty(_fileno(stream)) != 0;
#else
  return isatty(fileno(stream)) != 0;
#endif
}

// NO_COLOR (including an empty value) and TERM=dumb take precedence.
static inline bool imtools_terminal_color_allowed(void) {
  const char *term = getenv("TERM");
  return !getenv("NO_COLOR") && (!term || strcmp(term, "dumb"));
}

// Color is a property of each output stream, never of redirected image bytes.
static inline bool imtools_terminal_color(FILE *stream) {
  if (!imtools_terminal_color_allowed())
    return false;
#ifdef _WIN32
  HANDLE h = (HANDLE)_get_osfhandle(_fileno(stream));
  DWORD mode;
  return h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode) &&
         SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#else
  return imtools_terminal_stream(stream);
#endif
}

// Return one printable UTF-8 character, replacing control bytes and invalid input.
static inline size_t imtools_terminal_char(const char **text, const char **printable) {
  const unsigned char *s = (const unsigned char *)*text;
  uint32_t cp = *s;
  size_t n = 1;
  *printable = "?";
  *text += 1;
  if (cp >= 0x80) {
    if (cp < 0xc2 || cp > 0xf4)
      return 1;
    n = cp < 0xe0 ? 2 : cp < 0xf0 ? 3 : 4;
    cp &= 0x7f >> n;
    for (size_t i = 1; i < n; i++) {
      if ((s[i] & 0xc0) != 0x80)
        return 1;
      cp = cp << 6 | (s[i] & 0x3f);
    }
    if ((n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) || (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
      return 1;
    *text += n - 1;
  }
  if (cp < 0x20 || (cp >= 0x7f && cp <= 0x9f) || (cp >= 0x2028 && cp <= 0x202e) || (cp >= 0x2066 && cp <= 0x2069))
    return 1;
  *printable = (const char *)s;
  return n;
}

// Render a filename into a bounded log field so each worker can emit its message in one write.
static inline const char *im_terminal_name(const char *path, char *buffer, size_t cap) {
  size_t used = 0;
  if (!cap)
    return "";
  while (*path) {
    const char *printable;
    size_t n = imtools_terminal_char(&path, &printable);
    if (n >= cap - used)
      break;
    memcpy(buffer + used, printable, n);
    used += n;
  }
  buffer[used] = 0;
  return buffer;
}

static inline void im_terminal_path(FILE *stream, const char *path) {
  while (*path) {
    const char *printable;
    size_t n = imtools_terminal_char(&path, &printable);
    fwrite(printable, 1, n, stream);
  }
}
#endif
