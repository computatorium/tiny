#ifdef __linux__
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "help.h"
#include "encode_process.h"
#include "../common/image_formats.h"
#include "../common/p6.h"

#if defined(__GNUC__) || defined(__clang__)
#define MAYBE_UNUSED __attribute__((unused))
#else
#define MAYBE_UNUSED
#endif

#include "picker.h"
#include "record.h"

#if defined(__linux__) && (defined(HAVE_X11) || defined(HAVE_WAYLAND))
void picker_linux_style(void);
#endif

typedef struct {
  uint8_t *p;
  size_t n, cap;
} Buf;

typedef struct {
  const char *name;
  bool (*init)(void);
  int (*screens)(Box *out, int max);
  int (*windows)(Win *out, int max); // Windows are listed front to back when the backend provides stacking order.
  int64_t (*focused)(void);          // Zero means no focused window and minus one requests the desktop chooser.
  bool (*grab)(Box r, int64_t win, Image *out); // A zero window ID captures the supplied desktop rectangle.
  bool (*picker_frame)(Box view, Image *out, Win *windows, int nwins);
  bool (*overlay)(void);
  int (*native_pick)(bool color, Image *out, uint8_t rgb[3]);
  void (*info)(void);
  bool cuts_windows; // X11 window captures include pixels drawn over the window.
} Backend;

#define VERSION "1.0"
enum { CAPTURE_LIMIT = 512u << 20 };

static bool image_bytes_ok(uint64_t w, uint64_t h, unsigned channels) {
  return w && h && channels && w <= CAPTURE_LIMIT / channels / h;
}

static struct {
  bool cursor, verbose, color_out, color_err, info, list;
} opt;

static bool (*stop_picker)(void);
#ifdef __APPLE__
static bool finder_launch;
static char finder_error[512];
#endif

enum { RESET, BOLD, DIM, RED, GREEN, YELLOW, BLUE, CYAN };
static const char *sgr(bool on, int c) {
  static const char *const codes[] = {"\033[0m",  "\033[1m",  "\033[2m",  "\033[31m",
                                      "\033[32m", "\033[33m", "\033[34m", "\033[36m"};
  return on ? codes[c] : "";
}
#define OUT(c) sgr(opt.color_out, c)
#define ERR(c) sgr(opt.color_err, c)

static const char *lab(const char *name) {
  static char buf[4][48];
  static int k;
  char *b = buf[k++ & 3];
  snprintf(b, sizeof buf[0], "%s%-10s%s", OUT(DIM), name, OUT(RESET));
  return b;
}

static MAYBE_UNUSED const char *yes_no(bool ok) {
  return ok ? (opt.color_out ? "\033[32myes\033[0m" : "yes") : (opt.color_out ? "\033[31mno\033[0m" : "no");
}

static double elapsed(void) {
  static struct timespec t0;
  struct timespec t;
  timespec_get(&t, TIME_UTC);
  if (!t0.tv_sec)
    t0 = t;
  return (double)(t.tv_sec - t0.tv_sec) + (t.tv_nsec - t0.tv_nsec) / 1e9;
}

static void note(const char *fmt, ...) {
  if (!opt.verbose)
    return;
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "%spst: %6.0f ms%s  ", ERR(DIM), elapsed() * 1e3, ERR(RESET)), vfprintf(stderr, fmt, ap),
      fputc('\n', stderr);
  va_end(ap);
}

static int die(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
#ifdef __APPLE__
  if (finder_launch && !*finder_error) {
    va_list copy;
    va_copy(copy, ap);
    vsnprintf(finder_error, sizeof finder_error, fmt, copy);
    va_end(copy);
  }
#endif
  fprintf(stderr, "%s%spst:%s ", ERR(BOLD), ERR(RED), ERR(RESET)), vfprintf(stderr, fmt, ap), fputc('\n', stderr);
  va_end(ap);
  return 1;
}

// All query words must match, with application names receiving more weight.

static const char *const kinds[][2] = {
    {"term terminal shell console tty cli", "terminal iterm kitty alacritty foot wezterm ghostty konsole xterm "
                                            "gnome-terminal tilix urxvt st windowsterminal cmd powershell pwsh warp"},
    {"browser web www internet", "firefox chrome chromium safari edge brave arc vivaldi opera librewolf zen epiphany"},
    {"editor code ide", "code vscode vscodium zed vim nvim neovim emacs sublime xcode idea clion pycharm kate gedit "
                        "helix notepad cursor"},
    {"mail email inbox", "mail thunderbird outlook geary evolution mimestream spark"},
    {"chat messages im", "slack discord teams messages telegram signal whatsapp element zoom"},
    {"music audio player", "music spotify plexamp vlc rhythmbox iina mpv"},
    {"files finder explorer folder", "finder explorer nautilus dolphin thunar nemo files pcmanfm"},
    {"notes docs writing", "notes obsidian notion bear word pages libreoffice onenote"},
    {"settings preferences prefs", "settings preferences control"},
};

static bool word_start(const char *s, size_t i) {
  return !i || !isalnum((unsigned char)s[i - 1]) || (isupper((unsigned char)s[i]) && islower((unsigned char)s[i - 1]));
}

static int edits(const char *a, int n, const char *b, int m) { // This computes the optimal string alignment distance.
  int d[33][33];
  if (n > 32 || m > 32)
    return 99;
  for (int i = 0; i <= n; i++)
    d[i][0] = i;
  for (int j = 0; j <= m; j++)
    d[0][j] = j;
  for (int i = 1; i <= n; i++)
    for (int j = 1; j <= m; j++) {
      int cost = a[i - 1] != b[j - 1];
      d[i][j] = lo(lo(d[i - 1][j] + 1, d[i][j - 1] + 1), d[i - 1][j - 1] + cost);
      if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
        d[i][j] = lo(d[i][j], d[i - 2][j - 2] + 1);
    }
  return d[n][m];
}

static bool has_word(const char *list, const char *w, size_t n, bool prefix) {
  for (const char *p = list; *p;) {
    size_t k = strcspn(p, " ");
    if ((k == n || (prefix && k < n && k >= 3)) && !strncmp(p, w, k))
      return true;
    p += k + (p[k] == ' ');
  }
  return false;
}

static int word_score(const char *orig, const char *low, const char *q) {
  size_t n = strlen(q), len = strlen(low);
  int best = 0;
  for (const char *hit = strstr(low, q); hit; hit = strstr(hit + 1, q)) {
    size_t at = hit - low, end = at + n;
    bool start = word_start(orig, at), whole = start && (end == len || !isalnum((unsigned char)low[end]));
    best = hi(best, whole ? 100 : start ? 85 : 60);
  }
  if (best)
    return best;
  int sub = 0, run = 0; // Adjacent letters and word starts increase a subsequence match's score.
  size_t j = 0, last = (size_t)-2;
  for (size_t i = 0; i < len && j < n; i++)
    if (low[i] == q[j])
      sub += word_start(orig, i) ? 10 : i == last + 1 ? 6 + run++ : (run = 0, 2), last = i, j++;
  if (j == n && n > 1)
    best = hi(best, 55 * sub / (10 * (int)n));
  for (size_t i = 0; i < len; i++) {
    if (!isalnum((unsigned char)low[i]) || (i && isalnum((unsigned char)low[i - 1])))
      continue;
    size_t k = i;
    while (k < len && isalnum((unsigned char)low[k]))
      k++;
    int d = edits(q, n, low + i, k - i), allowed = n >= 8 ? 2 : n >= 4 ? 1 : 0;
    if (d <= allowed)
      best = hi(best, 50 - 15 * d);
  }
  for (size_t c = 0; c < sizeof kinds / sizeof *kinds; c++) {
    if (!has_word(kinds[c][0], q, n, false))
      continue;
    for (size_t i = 0; i < len; i++) {
      if (i && isalnum((unsigned char)low[i - 1]))
        continue;
      size_t k = i;
      while (k < len && (isalnum((unsigned char)low[k]) || low[k] == '-'))
        k++;
      if (has_word(kinds[c][1], low + i, k - i, true))
        best = hi(best, 70);
    }
  }
  return best;
}

// A query scores zero if any word fails to match the window title.
static double fuzzy(const char *title, const char *query) {
  char low[256], word[64];
  size_t n = 0, app = strcspn(title, ":");
  for (; title[n] && n < sizeof low - 1; n++)
    low[n] = tolower((unsigned char)title[n]);
  low[n] = 0;
  double total = 0;
  int words = 0;
  char app_low[256], app_orig[256];
  snprintf(app_low, sizeof app_low, "%.*s", (int)app, low),
      snprintf(app_orig, sizeof app_orig, "%.*s", (int)app, title);
  for (const char *p = query; *p;) {
    while (*p && !isalnum((unsigned char)*p))
      p++;
    size_t k = 0;
    for (; isalnum((unsigned char)p[k]) || p[k] == '-' || p[k] == '.'; k++)
      if (k < sizeof word - 1)
        word[k] = tolower((unsigned char)p[k]);
    if (!k)
      break;
    word[k < sizeof word ? k : sizeof word - 1] = 0, p += k, words++;
    double s = fmax(1.2 * word_score(app_orig, app_low, word), word_score(title, low, word));
    if (s <= 0)
      return 0;
    total += s;
  }
  return words ? total / words : 0;
}

static void *xalloc(void *p, size_t n) {
  if (!(p = realloc(p, n ? n : 1)))
    fputs("pst: out of memory\n", stderr), exit(1);
  return p;
}

static uint8_t *reserve(Buf *b, size_t n) {
  if (n > SIZE_MAX - b->n)
    fputs("pst: buffer too large\n", stderr), exit(1);
  size_t need = b->n + n;
  if (need > b->cap)
    b->p = xalloc(b->p, b->cap = need <= SIZE_MAX / 2 ? need * 2 : need);
  return b->p ? b->p + b->n : NULL;
}

static void put(Buf *b, const void *s, size_t n) {
  if (!n)
    return;
  memcpy(reserve(b, n), s, n);
  b->n += n;
}

static void put16(Buf *b, unsigned v) { put(b, (uint8_t[]){v >> 8, v}, 2); }
static void put32(Buf *b, uint32_t v) { put(b, (uint8_t[]){v >> 24, v >> 16, v >> 8, v}, 4); }

// A negative stride reads a bottom-up RGBX or BGRX source.
MAYBE_UNUSED static Image take(int w, int h, const uint8_t *px, ptrdiff_t stride, bool bgr) {
  Image im = {w, h, xalloc(NULL, (size_t)w * h * 3)};
  uint8_t *o = im.rgb;
#define TAKE(r, b)                                                                                                     \
  for (int y = 0; y < h; y++)                                                                                          \
    for (const uint8_t *p = px + y * stride, *e = p + 4 * w; p < e; p += 4, o += 3)                                    \
      o[0] = p[r], o[1] = p[1], o[2] = p[b];
  if (bgr)
    TAKE(2, 0)
  else
    TAKE(0, 2)
#undef TAKE
  return im;
}

// Map the source's logical rectangle into the destination's scaled viewport.
MAYBE_UNUSED static void compose(Image *dst, Box view, double scale, const Image *src, Box from) {
  Box b = meet(view, from);
  if (empty(b))
    return;
  int x0 = lround((b.x - view.x) * scale), x1 = lo(dst->w, lround((b.x + b.w - view.x) * scale));
  int y0 = lround((b.y - view.y) * scale), y1 = lo(dst->h, lround((b.y + b.h - view.y) * scale));
  double sx = (double)src->w / from.w, sy = (double)src->h / from.h;
  int *col = xalloc(NULL, sizeof *col * (x1 > x0 ? x1 - x0 : 1));
  for (int x = x0; x < x1; x++)
    col[x - x0] = hi(0, lo(src->w - 1, (int)(((x + .5) / scale + view.x - from.x) * sx)));
  for (int y = y0; y < y1; y++) {
    int sy_row = hi(0, lo(src->h - 1, (int)(((y + .5) / scale + view.y - from.y) * sy)));
    const uint8_t *row = src->rgb + (size_t)sy_row * src->w * 3;
    uint8_t *o = dst->rgb + ((size_t)y * dst->w + x0) * 3;
    for (int x = x0; x < x1; x++, o += 3)
      memcpy(o, row + col[x - x0] * 3, 3);
  }
  free(col);
}

// Reuse an exact single part when composing the captured region.
MAYBE_UNUSED static bool assemble(Box r, double scale, int n, Image *part, const Box *from, Image *out) {
  double w = round(r.w * scale), h = round(r.h * scale);
  if (!(w >= 1 && w <= INT_MAX && h >= 1 && h <= INT_MAX) || !image_bytes_ok(w, h, 3)) {
    for (int i = 0; i < n; i++)
      free(part[i].rgb);
    return die("composited capture is too large or has invalid dimensions"), false;
  }
  if (n == 1 && same(from[0], r) && part[0].w == w && part[0].h == h)
    return *out = part[0], true;
  *out = (Image){w, h, calloc((size_t)w * (size_t)h, 3)};
  for (int i = 0; i < n; i++)
    if (out->rgb)
      compose(out, r, scale, &part[i], from[i]);
  for (int i = 0; i < n; i++)
    free(part[i].rgb);
  return out->rgb != NULL;
}

static Image crop(Image im, Box r) {
  Image out = {r.w, r.h, xalloc(NULL, (size_t)r.w * r.h * 3)};
  for (int y = 0; y < r.h; y++)
    memcpy(out.rgb + (size_t)y * r.w * 3, im.rgb + ((size_t)(r.y + y) * im.w + r.x) * 3, (size_t)r.w * 3);
  return out;
}

static int paeth(int a, int b, int c) {
  int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
  return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

static uint8_t residual_cost(uint8_t r) {
  uint8_t opposite = -r;
  return r < opposite ? r : opposite;
}

static uint8_t *png_filter(const Image *im, size_t *size) {
  size_t row = 3 * (size_t)im->w, stride = row + 1;
  uint8_t *out = xalloc(NULL, *size = stride * im->h);
  uint8_t *scratch = xalloc(NULL, 3 * row), *zero = memset(scratch + 2 * row, 0, row);
  for (int y = 0; y < im->h; y++) {
    const uint8_t *cur = im->rgb + y * row, *up = y ? cur - row : zero;
    uint8_t *dst = out + y * stride, *t = scratch, *winner = scratch + row;
    uint64_t best = UINT64_MAX;
    for (int f = 0; f < 5; f++) {
      uint64_t sum = 0;
#define PREDICT(first, rest)                                                                                           \
  for (size_t i = 0; i < 3; i++) {                                                                                     \
    int b = up[i];                                                                                                     \
    (void)b, t[i] = cur[i] - (first);                                                                                  \
    sum += residual_cost(t[i]);                                                                                        \
  }                                                                                                                    \
  for (size_t i = 3; i < row; i++) {                                                                                   \
    int a = cur[i - 3], b = up[i], c = up[i - 3];                                                                      \
    (void)a, (void)b, (void)c, t[i] = cur[i] - (rest);                                                                 \
    sum += residual_cost(t[i]);                                                                                        \
  }
      switch (f) {
      case 0:
        PREDICT(0, 0) break;
      case 1:
        PREDICT(0, a) break;
      case 2:
        PREDICT(b, b) break;
      case 3:
        PREDICT(b >> 1, (a + b) >> 1) break;
      default:
        PREDICT(b, paeth(a, b, c))
      }
#undef PREDICT
      if (sum < best) {
        best = sum, *dst = f;
        uint8_t *tmp = t;
        t = winner, winner = tmp;
      }
    }
    memcpy(dst + 1, winner, row);
  }
  free(scratch);
  return out;
}

typedef struct {
  Buf *out;
  uint32_t acc;
  int n;
} Bits;

static void bits(Bits *w, uint32_t v, int n) { // DEFLATE packs field bits least significant first.
  for (w->acc |= v << w->n, w->n += n; w->n >= 8; w->acc >>= 8, w->n -= 8)
    put(w->out, &(uint8_t){w->acc}, 1);
}

static void code(Bits *w, uint32_t c, int n) { // DEFLATE emits Huffman codes most significant bit first.
  uint32_t r = 0;
  for (int i = 0; i < n; i++)
    r |= (c >> i & 1) << (n - 1 - i);
  bits(w, r, n);
}

static void sym(Bits *w, int s) { // The table stores the reversed fixed Huffman codes.
  static uint16_t rev[288];
  static uint8_t len[288];
  if (!len[0])
    for (int v = 0; v < 288; v++) {
      int c = v < 144   ? 0x30 + v
              : v < 256 ? 0x190 + v - 144
              : v < 280 ? v - 256
                        : 0xc0 + v - 280,
          n = v < 144   ? 8
              : v < 256 ? 9
              : v < 280 ? 7
                        : 8;
      for (int i = 0; i < n; i++)
        rev[v] |= (c >> i & 1) << (n - 1 - i);
      len[v] = n;
    }
  bits(w, rev[s], len[s]);
}

static size_t match_length(const uint8_t *a, const uint8_t *b, size_t limit) {
  size_t len = 0;
  while (limit - len >= sizeof(uint64_t)) {
    uint64_t left, right;
    memcpy(&left, a + len, sizeof left);
    memcpy(&right, b + len, sizeof right);
    if (left != right)
      break;
    len += sizeof left;
  }
  while (len < limit && a[len] == b[len])
    len++;
  return len;
}

static void deflate_fixed(Buf *out, const uint8_t *s, size_t n) {
  int lbase[29], lext[29], dbase[30], dext[30];
  for (int i = 0, b = 3; i < 29; b += 1 << lext[i++])
    lext[i] = i < 8 || i == 28 ? 0 : (i - 4) / 4, lbase[i] = i == 28 ? 258 : b;
  for (int i = 0, b = 1; i < 30; b += 1 << dext[i++])
    dext[i] = i < 4 ? 0 : (i - 2) / 2, dbase[i] = b;
  size_t *head = xalloc(NULL, (1u << 15) * sizeof *head); // Each hash entry holds the previous byte offset plus one.
  memset(head, 0, (1u << 15) * sizeof *head);
#define HASH(i) (((uint32_t)s[i] << 16 | s[(i) + 1] << 8 | s[(i) + 2]) * 2654435761u >> 17)
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < n;
       a %= 65521, b %= 65521) // Chunks of 5552 bytes keep the Adler sums within 32 bits before reduction.
    for (size_t e = i + 5552 < n ? i + 5552 : n; i < e; i++)
      a += s[i], b += a;
  Bits w = {.out = out};
  put(out, "\x78\x01", 2), bits(&w, 1, 1), bits(&w, 1, 2); // The zlib stream contains one final fixed-Huffman block.
  for (size_t i = 0; i < n;) {
    size_t len = 0, dist = 0;
    if (i + 3 <= n) {
      size_t h = HASH(i), j = head[h];
      head[h] = i + 1;
      if (j-- && i - j <= 32768) {
        dist = i - j;
        len = match_length(s + j, s + i, n - i < 258 ? n - i : 258);
      }
    }
    if (len < 3) {
      sym(&w, s[i++]);
      continue;
    }
    int c = 28;
    while (lbase[c] > (int)len)
      c--;
    sym(&w, 257 + c), bits(&w, len - lbase[c], lext[c]);
    for (c = 29; dbase[c] > (int)dist;)
      c--;
    code(&w, c, 5), bits(&w, dist - dbase[c], dext[c]);
    for (size_t k = i + 1; k < i + len && k + 3 <= n; k++)
      head[HASH(k)] = k + 1;
    i += len;
  }
#undef HASH
  sym(&w, 256), bits(&w, 0, 7), put32(out, b << 16 | a); // Finish the block and append its Adler-32 checksum.
  free(head);
}

#ifdef HAVE_ZLIB
#include <zlib.h>
#endif

static uint32_t crc32_of(const uint8_t *p, size_t n) {
#ifdef HAVE_ZLIB
  return crc32(0, p, n);
#endif
  static uint32_t table[256];
  if (!table[1])
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++)
        c = c >> 1 ^ (0xedb88320u & -(c & 1));
      table[i] = c;
    }
  uint32_t c = ~0u;
  while (n--)
    c = table[(c ^ *p++) & 255] ^ c >> 8;
  return ~c;
}

static void chunk(Buf *b, const char *type, const void *data, size_t n) {
  put32(b, n);
  size_t at = b->n;
  put(b, type, 4), put(b, data, n);
  put32(b, crc32_of(b->p + at, n + 4));
}

static bool png_encode(const Image *im, Buf *out, bool system_zlib) {
#ifndef HAVE_ZLIB
  if (system_zlib)
    return false;
#endif
  size_t n;
  uint8_t *raw = png_filter(im, &n);
  Buf z = {0};
#ifdef HAVE_ZLIB
  if (system_zlib) {
    uLongf zn = compressBound(n);
    if (compress2(reserve(&z, zn), &zn, raw, n, 6) != Z_OK)
      return free(raw), free(z.p), false;
    z.n = zn;
  } else
#endif
    deflate_fixed(&z, raw, n);
  uint8_t ihdr[13] = {im->w >> 24, im->w >> 16, im->w >> 8, im->w, im->h >> 24, im->h >> 16, im->h >> 8, im->h, 8, 2};
  put(out, "\x89PNG\r\n\x1a\n", 8);
  chunk(out, "IHDR", ihdr, 13), chunk(out, "sRGB", "\0", 1); // All capture backends supply sRGB pixels.
  for (size_t at = 0; at < z.n; at += 1u << 30)
    chunk(out, "IDAT", z.p + at, z.n - at < 1u << 30 ? z.n - at : 1u << 30);
  chunk(out, "IEND", NULL, 0);
  free(raw), free(z.p);
  return true;
}

static const uint8_t zigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                   12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                   35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                   58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
static const uint8_t qbase[2][64] = {
    {16, 11,  10,  16, 24, 40, 51, 61, 12,  12,  14,  19,  26, 58, 60, 55,  14,  13,  16,  24, 40, 57,
     69, 56,  14,  17, 22, 29, 51, 87, 80,  62,  18,  22,  37, 56, 68, 109, 103, 77,  24,  35, 55, 64,
     81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98,  112, 100, 103, 99},
    {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99,
     99, 99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
     99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99}};
static const uint8_t dc_bits[2][16] = {{0, 1, 5, 1, 1, 1, 1, 1, 1}, {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1}};
static const uint8_t ac_bits[2][16] = {{0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d},
                                       {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77}};
static const uint8_t dc_vals[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t ac_vals[2][162] = {
    {0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71,
     0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72,
     0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37,
     0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
     0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83,
     0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
     0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
     0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
     0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa},
    {0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22,
     0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1,
     0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36,
     0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
     0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
     0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
     0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
     0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
     0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa}};

typedef struct {
  uint16_t code[256];
  uint8_t len[256];
} Huff;
typedef struct {
  Buf *out;
  uint32_t acc;
  int n;
} JBits;

static void huff(Huff *h, const uint8_t *nbits, const uint8_t *vals) {
  for (int l = 0, k = 0, c = 0; l < 16; l++, c <<= 1)
    for (int i = 0; i < nbits[l]; i++, k++)
      h->code[vals[k]] = c++, h->len[vals[k]] = l + 1;
}

static void jbits(JBits *w, uint32_t v,
                  int n) { // JPEG packs bits most significant first and stuffs a zero after each 0xff byte.
  for (w->acc = w->acc << n | (v & ((1u << n) - 1)), w->n += n; w->n >= 8; w->n -= 8) {
    uint8_t c = w->acc >> (w->n - 8);
    put(w->out, &c, 1);
    if (c == 0xff)
      put(w->out, "", 1);
  }
}

static void jsym(JBits *w, const Huff *h, int s) { jbits(w, h->code[s], h->len[s]); }

static int magnitude(int v) {
  int n = 0;
  for (v = abs(v); v; v >>= 1)
    n++;
  return n;
}

static void jvalue(JBits *w, int v, int n) { jbits(w, v < 0 ? v - 1 : v, n); }

// Return the quantized DC coefficient for prediction of the next block.
static int jblock(JBits *w, const float in[64], const float cosine[8][8], const float scale[64], int dc,
                  const Huff *hdc, const Huff *hac) {
  float rows[64] = {0}, cols[64] = {0}; // The inner loop runs along u to preserve summation order during vectorization.
  int z[64];
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++)
      for (int u = 0; u < 8; u++)
        rows[y * 8 + u] += cosine[u][x] * in[y * 8 + x];
  for (int v = 0; v < 8; v++)
    for (int y = 0; y < 8; y++)
      for (int u = 0; u < 8; u++)
        cols[v * 8 + u] += cosine[v][y] * rows[y * 8 + u];
  for (int i = 0; i < 64; i++)
    z[i] = (int)lroundf(cols[i] * scale[i]);
  int diff = z[0] - dc, n = magnitude(diff), run = 0;
  jsym(w, hdc, n), jvalue(w, diff, n);
  for (int k = 1; k < 64; k++) {
    int v = z[zigzag[k]];
    if (!v) {
      run++;
      continue;
    }
    for (; run >= 16; run -= 16)
      jsym(w, hac, 0xf0);
    n = magnitude(v);
    jsym(w, hac, run << 4 | n), jvalue(w, v, n);
    run = 0;
  }
  if (run)
    jsym(w, hac, 0x00);
  return z[0];
}

static void marker(Buf *b, int m, const void *data, size_t n) {
  put(b, (uint8_t[]){0xff, m}, 2), put16(b, n + 2), put(b, data, n);
}

static bool jpg_builtin(int fmt, const Image *im, int q, Buf *out) {
  (void)fmt;
  if (im->w > 65535 || im->h > 65535)
    return false;
  float cosine[8][8], scale[2][64];
  uint8_t dqt[130], sof[15] = {8, im->h >> 8, im->h, im->w >> 8, im->w, 3, 1, 0x11, 0, 2, 0x11, 1, 3, 0x11, 1};
  int s = q < 50 ? 5000 / q : 200 - 2 * q;
  for (int u = 0; u < 8; u++)
    for (int x = 0; x < 8; x++)
      cosine[u][x] = (u ? .5f : sqrtf(.125f)) * cosf((2 * x + 1) * u * 3.14159265f / 16);
  for (int t = 0; t < 2; t++) {
    dqt[t * 65] = t;
    for (int i = 0; i < 64; i++) {
      int v = (qbase[t][zigzag[i]] * s + 50) / 100;
      v = v < 1 ? 1 : v > 255 ? 255 : v;
      dqt[t * 65 + 1 + i] = v, scale[t][zigzag[i]] = 1.f / v;
    }
  }
  Huff hdc[2], hac[2];
  Buf dht = {0};
  for (int t = 0; t < 2; t++) {
    huff(&hdc[t], dc_bits[t], dc_vals), huff(&hac[t], ac_bits[t], ac_vals[t]);
    put(&dht, &(uint8_t){t}, 1), put(&dht, dc_bits[t], 16), put(&dht, dc_vals, 12);
    put(&dht, &(uint8_t){0x10 | t}, 1), put(&dht, ac_bits[t], 16), put(&dht, ac_vals[t], 162);
  }
  put(out, "\xff\xd8", 2);
  marker(out, 0xe0, "JFIF\0\1\1\0\0\1\0\1\0\0", 14);
  marker(out, 0xdb, dqt, sizeof dqt), marker(out, 0xc0, sof, sizeof sof), marker(out, 0xc4, dht.p, dht.n);
  marker(out, 0xda, (uint8_t[]){3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0}, 10);
  free(dht.p);
  JBits w = {.out = out};
  int dc[3] = {0};
  for (int by = 0; by < im->h; by += 8)
    for (int bx = 0; bx < im->w; bx += 8) {
      float ycc[3][64];
      for (int i = 0; i < 64; i++) {
        const uint8_t *p = im->rgb + ((size_t)lo(by + i / 8, im->h - 1) * im->w + lo(bx + i % 8, im->w - 1)) * 3;
        ycc[0][i] = .299f * p[0] + .587f * p[1] + .114f * p[2] - 128;
        ycc[1][i] = -.168736f * p[0] - .331264f * p[1] + .5f * p[2];
        ycc[2][i] = .5f * p[0] - .418688f * p[1] - .081312f * p[2];
      }
      for (int c = 0; c < 3; c++)
        dc[c] = jblock(&w, ycc[c], cosine, scale[c > 0], dc[c], &hdc[c > 0], &hac[c > 0]);
    }
  jbits(&w, 0x7f, 7); // JPEG pads the last byte with ones.
  put(out, "\xff\xd9", 2);
  return true;
}

MAYBE_UNUSED static int cpus(void);
static void nap(double seconds);

#ifdef HAVE_TURBOJPEG
#include <turbojpeg.h>
#endif
#ifdef HAVE_JXL
#include <jxl/encode.h>
#include <jxl/thread_parallel_runner.h>
#include "../common/jxl_quality.h"
#endif
#ifdef HAVE_AVIF
#include <avif/avif.h>
#endif

static bool png_zlib(int fmt, const Image *im, int q, Buf *out) {
  return (void)fmt, (void)q, png_encode(im, out, true);
}
static bool png_builtin(int fmt, const Image *im, int q, Buf *out) {
  return (void)fmt, (void)q, png_encode(im, out, false);
}

static bool jpg_turbo(int fmt, const Image *im, int q, Buf *out) {
  (void)fmt, (void)im, (void)q, (void)out;
#ifdef HAVE_TURBOJPEG
  tjhandle tj = tjInitCompress();
  unsigned char *jpg = NULL;
  unsigned long n = 0;
  bool ok = tj && !tjCompress2(tj, im->rgb, im->w, 0, im->h, TJPF_RGB, &jpg, &n, TJSAMP_444, q, TJFLAG_ACCURATEDCT);
  if (ok)
    put(out, jpg, n);
  tjFree(jpg);
  if (tj)
    tjDestroy(tj);
  return ok;
#else
  return false;
#endif
}

static bool jxl_lib(int fmt, const Image *im, int q, Buf *out) {
  (void)fmt, (void)im, (void)q, (void)out;
#ifdef HAVE_JXL
  JxlEncoder *enc = JxlEncoderCreate(NULL);
  void *runner = JxlThreadParallelRunnerCreate(NULL, cpus());
  JxlBasicInfo info;
  JxlEncoderInitBasicInfo(&info);
  info.xsize = im->w, info.ysize = im->h, info.bits_per_sample = 8, info.num_color_channels = 3;
  info.uses_original_profile = q >= 100;
  JxlColorEncoding color;
  JxlColorEncodingSetToSRGB(&color, JXL_FALSE);
  JxlPixelFormat format = {3, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0};
  bool ok = enc && runner && JxlEncoderSetParallelRunner(enc, JxlThreadParallelRunner, runner) == JXL_ENC_SUCCESS &&
            JxlEncoderSetBasicInfo(enc, &info) == JXL_ENC_SUCCESS &&
            JxlEncoderSetColorEncoding(enc, &color) == JXL_ENC_SUCCESS;
  JxlEncoderFrameSettings *frame = ok ? JxlEncoderFrameSettingsCreate(enc, NULL) : NULL;
  ok = frame &&
       (q >= 100 ? JxlEncoderSetFrameLossless(frame, JXL_TRUE)
                 : JxlEncoderSetFrameDistance(frame, JxlEncoderDistanceFromQuality(q))) == JXL_ENC_SUCCESS &&
       JxlEncoderAddImageFrame(frame, &format, im->rgb, (size_t)im->w * im->h * 3) == JXL_ENC_SUCCESS;
  JxlEncoderStatus status = JXL_ENC_NEED_MORE_OUTPUT;
  if (ok)
    JxlEncoderCloseInput(enc);
  while (ok && status == JXL_ENC_NEED_MORE_OUTPUT) {
    uint8_t *next = reserve(out, 1 << 20);
    size_t avail = out->cap - out->n;
    status = JxlEncoderProcessOutput(enc, &next, &avail);
    out->n = next - out->p;
  }
  if (runner)
    JxlThreadParallelRunnerDestroy(runner);
  if (enc)
    JxlEncoderDestroy(enc);
  return ok && status == JXL_ENC_SUCCESS;
#else
  return false;
#endif
}

static bool avif_lib(int fmt, const Image *im, int q, Buf *out) {
  (void)fmt, (void)im, (void)q, (void)out;
#ifdef HAVE_AVIF
  avifImage *img = avifImageCreate(im->w, im->h, 8, AVIF_PIXEL_FORMAT_YUV444);
  avifEncoder *enc = avifEncoderCreate();
  avifRWData data = AVIF_DATA_EMPTY;
  bool ok = img && enc;
  if (ok) {
    img->colorPrimaries = AVIF_COLOR_PRIMARIES_BT709;
    img->transferCharacteristics = AVIF_TRANSFER_CHARACTERISTICS_SRGB;
    img->matrixCoefficients = q >= 100 ? AVIF_MATRIX_COEFFICIENTS_IDENTITY : AVIF_MATRIX_COEFFICIENTS_BT601;
    img->yuvRange = AVIF_RANGE_FULL;
    avifRGBImage rgb;
    avifRGBImageSetDefaults(&rgb, img);
    rgb.format = AVIF_RGB_FORMAT_RGB, rgb.pixels = im->rgb, rgb.rowBytes = im->w * 3;
#if AVIF_VERSION_MAJOR >= 1
    enc->quality = q;
#else
    enc->minQuantizer = enc->maxQuantizer = q >= 100 ? AVIF_QUANTIZER_LOSSLESS : (100 - q) * 63 / 100;
#endif
    enc->speed = 8, enc->maxThreads = cpus();
    if (q >= 100 && avifCodecName(AVIF_CODEC_CHOICE_AOM, AVIF_CODEC_FLAG_CAN_ENCODE))
      enc->codecChoice = AVIF_CODEC_CHOICE_AOM; // The AOM encoder supports exact lossless AVIF.
    ok = avifImageRGBToYUV(img, &rgb) == AVIF_RESULT_OK && avifEncoderWrite(enc, img, &data) == AVIF_RESULT_OK;
  }
  if (ok)
    put(out, data.data, data.size);
  avifRWDataFree(&data);
  if (enc)
    avifEncoderDestroy(enc);
  if (img)
    avifImageDestroy(img);
  return ok;
#else
  return false;
#endif
}

static bool ppm_encode(int fmt, const Image *im, int quality, Buf *out) {
  (void)fmt, (void)quality;
  char header[64];
  size_t pixels;
  size_t n = imtools_p6_header(header, im->w, im->h, &pixels);
  if (!n || pixels > SIZE_MAX - n)
    return false;
  size_t size = n + pixels;
  if (out->cap < size)
    out->p = xalloc(out->p, out->cap = size);
  memcpy(out->p, header, n);
  memcpy(out->p + n, im->rgb, pixels);
  out->n = size;
  return true;
}

enum { PNG = IMTOOLS_FMT_PNG, JPG = IMTOOLS_FMT_JPG, JXL = IMTOOLS_FMT_JXL, AVIF = IMTOOLS_FMT_AVIF };
typedef bool Encoder(int fmt, const Image *im, int quality, Buf *out);
static Encoder os_encode;
static const char *const OS_CODEC;
static const struct {
  const char *name;
  Encoder *fn;
} encoders[IMTOOLS_FMT_COUNT][3] = {
    [PNG] = {{"zlib", png_zlib}, {NULL, os_encode}, {"built-in", png_builtin}},
    [JPG] = {{NULL, os_encode}, {"libjpeg-turbo", jpg_turbo}, {"built-in", jpg_builtin}},
    [JXL] = {{NULL, os_encode}, {"libjxl", jxl_lib}},
    [AVIF] = {{NULL, os_encode}, {"libavif", avif_lib}},
    [IMTOOLS_FMT_PPM] = {{"built-in", ppm_encode}},
};
#define PST_MIME(id, ext, mime) mime,
static const char *const format_mime[] = {IMTOOLS_IMAGE_FORMATS(PST_MIME)};
#undef PST_MIME

static int format_of(const char *ext) {
  int f = imtools_format_from_name(ext);
  return f == IMTOOLS_FMT_SVG || f == IMTOOLS_FMT_RAW || f == IMTOOLS_FMT_PDF ? -1 : f;
}

static bool encode(int fmt, const Image *im, int q, Buf *out) {
  for (int i = 0; i < 3 && encoders[fmt][i].fn; i++) {
    Encoder *fn = encoders[fmt][i].fn;
    const char *name = encoders[fmt][i].name ? encoders[fmt][i].name : OS_CODEC;
    out->n = 0;
    if (!name)
      continue;
    if (fn(fmt, im, q, out))
      return note("encoded %s with %s (%lu bytes)", imtools_format_ext[fmt], name, (unsigned long)out->n), true;
    note("%s cannot encode %s, trying the next encoder", name, imtools_format_ext[fmt]);
  }
  if (!encoders[fmt][0].fn || fmt == JXL || fmt == AVIF) {
    uint8_t *bytes;
    size_t size;
    if (pst_im_encode(imtools_format_ext[fmt], q, im->w, im->h, im->rgb, &bytes, &size)) {
      free(out->p);
      *out = (Buf){bytes, size, size};
      note("encoded %s with im (%zu bytes)", imtools_format_ext[fmt], size);
      return true;
    }
  }
  return false;
}

#if defined(__APPLE__)
#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

static const char *const OS_CODEC = "ImageIO";

static bool mac_init(void) {
  if (@available(macOS 14.0, *)) {
  } else
    return die("needs macOS 14 or later"), false;
  if (opt.info || opt.list || CGPreflightScreenCaptureAccess())
    return true;
  if (CGRequestScreenCaptureAccess())
    return true;
  die("Allow Screen Recording in System Settings > Privacy & Security, then open pst again.");
  return false;
}

static Box box_of(CGRect r) { return (Box){r.origin.x, r.origin.y, r.size.width, r.size.height}; }

static int mac_screens(Box *out, int max) {
  CGDirectDisplayID ids[16];
  uint32_t n = 0;
  if (CGGetActiveDisplayList(16, ids, &n) != kCGErrorSuccess)
    return 0;
  for (int i = 0; i < (int)n && i < max; i++)
    out[i] = box_of(CGDisplayBounds(ids[i]));
  return lo(n, max);
}

static int mac_windows(Win *out, int max) {
  NSArray *list = CFBridgingRelease(CGWindowListCopyWindowInfo(
      kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
  int n = 0;
  for (NSDictionary *d in list) {
    if (n == max)
      break;
    if ([d[(id)kCGWindowLayer] intValue])
      continue; // Skip nonstandard window layers such as menus and desktop overlays.
    CGRect b = CGRectZero;
    CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)d[(id)kCGWindowBounds], &b);
    out[n] = (Win){.id = [d[(id)kCGWindowNumber] longValue], .r = box_of(b)};
    snprintf(out[n++].title, sizeof out->title, "%s: %s", [d[(id)kCGWindowOwnerName] UTF8String] ?: "",
             [d[(id)kCGWindowName] UTF8String] ?: "");
  }
  return n;
}

static int64_t mac_focused(void) {
  Win w;
  return mac_windows(&w, 1) ? w.id : 0;
}

typedef void (^Done)(id, NSError *);
static id await(void (^start)(Done)) { // ScreenCaptureKit may need the main run loop while the request is pending.
  __block id result;
  __block bool done = false;
  start(^(id r, NSError *e) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (e)
        note("%s", e.localizedDescription.UTF8String);
      result = r, done = true;
    });
  });
  uint64_t limit = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + UINT64_C(20000000000);
  while (!done && clock_gettime_nsec_np(CLOCK_UPTIME_RAW) < limit)
    [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
  if (!done)
    note("ScreenCaptureKit did not answer");
  return result;
}

static bool shoot(SCContentFilter *filter, SCStreamConfiguration *cfg, Image *out) {
  __attribute__((objc_precise_lifetime)) id shot = await(^(Done done) {
    [SCScreenshotManager captureImageWithFilter:filter
                                  configuration:cfg
                              completionHandler:^(CGImageRef img, NSError *e) {
                                done((__bridge id)img, e);
                              }];
  });
  if (!shot)
    return false;
  CGImageRef img = (__bridge CGImageRef)shot;
  size_t w = CGImageGetWidth(img), h = CGImageGetHeight(img);
  if (!w || !h || w > INT_MAX || h > INT_MAX || !image_bytes_ok(w, h, 4))
    return false;
  uint8_t *px = xalloc(NULL, w * h * 4);
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = cs ? CGBitmapContextCreate(px, w, h, 8, w * 4, cs, (CGBitmapInfo)kCGImageAlphaNoneSkipLast) : NULL;
  if (!ctx) {
    free(px);
    if (cs)
      CGColorSpaceRelease(cs);
    return false;
  }
  CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img);
  CGContextRelease(ctx), CGColorSpaceRelease(cs);
  uint8_t *o = px; // Packing in place is safe because every RGB write stays behind its RGBX source.
  for (size_t i = 0; i < w * h; i++, o += 3)
    o[0] = px[4 * i], o[1] = px[4 * i + 1], o[2] = px[4 * i + 2];
  *out = (Image){w, h, xalloc(px, w * h * 3)};
  return true;
}

static int mac_lock(void) {
  char path[1024];
  const char *tmp = getenv("TMPDIR");
  if (snprintf(path, sizeof path, "%s/pst-%lu.lock", tmp && *tmp ? tmp : "/tmp", (unsigned long)getuid()) >=
      (int)sizeof path)
    return die("capture lock path too long"), -1;
  int lock = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
  struct stat st;
  if (lock < 0 || fstat(lock, &st) || !S_ISREG(st.st_mode) || st.st_uid != getuid() || st.st_nlink != 1 ||
      (st.st_mode & 077)) {
    if (lock >= 0)
      close(lock);
    return die("unsafe capture lock: %s", path), -1;
  }
  uint64_t limit = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + UINT64_C(20000000000);
  do {
    if (!flock(lock, LOCK_EX | LOCK_NB))
      return lock;
    if (errno != EWOULDBLOCK && errno != EINTR)
      break;
    nap(0.05);
  } while (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) < limit);
  close(lock);
  return die("capture lock is unavailable"), -1;
}

static Box mac_pixel_size(double w, double h) {
  w = round(w), h = round(h);
  if (!(w >= 1 && w <= INT_MAX && h >= 1 && h <= INT_MAX) || !image_bytes_ok(w, h, 4))
    return (Box){0};
  return (Box){.w = (int)w, .h = (int)h};
}

static bool mac_size(SCStreamConfiguration *cfg, Box size) {
  if (empty(size))
    return false;
  cfg.width = size.w, cfg.height = size.h;
  return true;
}

static Box mac_window_size(SCWindow *window, SCContentFilter *filter) {
  float scale = [SCShareableContent infoForFilter:filter].pointPixelScale;
  CGRect frame = window.frame;
  return mac_pixel_size(frame.size.width * scale, frame.size.height * scale);
}

static bool mac_capture(Box r, int64_t win, Image *out, Win *windows, int nwins) {
  SCShareableContent *sc = await(^(Done done) {
    [SCShareableContent getShareableContentWithCompletionHandler:done];
  });
  if (!sc)
    return false;
  SCStreamConfiguration *cfg = [SCStreamConfiguration new];
  cfg.showsCursor = opt.cursor, cfg.colorSpaceName = kCGColorSpaceSRGB;
  if (win) { // A desktop-independent window capture can include occluded content.
    for (SCWindow *w in sc.windows) {
      if (w.windowID != win)
        continue;
      SCContentFilter *filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:w];
      cfg.ignoreShadowsSingleWindow = YES;
      return mac_size(cfg, mac_window_size(w, filter)) && shoot(filter, cfg, out);
    }
    return false;
  }
  // Capture each display's share of the region at its own scale, then compose at the finest scale.
  Image part[16];
  Box from[16];
  int n = 0;
  double scale = 0;
  for (SCDisplay *d in sc.displays) {
    Box b = meet(r, box_of(d.frame));
    if (empty(b) || n == 16)
      continue;
    SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:d excludingWindows:@[]];
    float s = [SCShareableContent infoForFilter:filter].pointPixelScale;
    cfg.sourceRect = CGRectMake(b.x - d.frame.origin.x, b.y - d.frame.origin.y, b.w, b.h);
    if (!mac_size(cfg, mac_pixel_size(b.w * s, b.h * s)) || !shoot(filter, cfg, &part[n])) {
      while (n--)
        free(part[n].rgb);
      return false;
    }
    from[n++] = b, scale = fmax(scale, s);
  }
  if (!n)
    return false;
  if (nwins)
    for (SCWindow *window in sc.windows)
      for (int i = 0; i < nwins; i++)
        if (windows[i].id == window.windowID) {
          SCContentFilter *filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:window];
          Box size = mac_window_size(window, filter);
          windows[i].pixel_w = size.w, windows[i].pixel_h = size.h;
          break;
        }
  return assemble(r, scale, n, part, from, out);
}

static bool mac_grab_with_windows(Box r, int64_t win, Image *out, Win *windows, int nwins) {
  int lock = mac_lock();
  if (lock < 0)
    return false;
  bool ok = mac_capture(r, win, out, windows, nwins);
  close(lock);
  return ok;
}

static bool mac_grab(Box r, int64_t win, Image *out) { return mac_grab_with_windows(r, win, out, NULL, 0); }

static bool mac_picker_frame(Box view, Image *out, Win *windows, int nwins) {
  return mac_grab_with_windows(view, 0, out, windows, nwins);
}

@interface PstPanel : NSPanel
@end
@implementation PstPanel
- (BOOL)canBecomeKeyWindow {
  return YES;
}
- (BOOL)canBecomeMainWindow {
  return NO;
}
@end

@interface PstView : NSView {
@public
  Box box; // These bounds use top-left desktop coordinates in points.
}
@end
@implementation PstView
- (BOOL)isFlipped {
  return YES;
}
- (BOOL)acceptsFirstResponder {
  return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent *)e {
  return YES;
}
- (instancetype)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame]))
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect
                                                       options:NSTrackingMouseMoved | NSTrackingCursorUpdate |
                                                               NSTrackingActiveAlways | NSTrackingInVisibleRect
                                                         owner:self
                                                      userInfo:nil]];
  return self;
}
- (void)cursorUpdate:(NSEvent *)e {
  [NSCursor.crosshairCursor set];
}
- (void)track:(NSEvent *)e {
  NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
  picker_move((box.x + p.x - picker.view.x) * picker.scale, (box.y + p.y - picker.view.y) * picker.scale);
}
- (void)mouseMoved:(NSEvent *)e {
  [self track:e];
}
- (void)mouseDragged:(NSEvent *)e {
  [self track:e];
}
- (void)mouseDown:(NSEvent *)e {
  [self track:e], picker_press();
}
- (void)mouseUp:(NSEvent *)e {
  [self track:e], picker_release();
}
- (void)rightMouseDown:(NSEvent *)e {
  picker_key(K_ESC);
}
- (void)keyDown:(NSEvent *)e {
  if (e.isARepeat && (e.keyCode < 123 || e.keyCode > 126))
    return;
  switch (e.keyCode) {
  case 53:
    picker_key(K_ESC);
    break;
  case 36:
  case 76:
    picker_key(K_ENTER);
    break;
  case 49:
    picker_key(K_SPACE);
    break;
  case 123:
    picker_key(K_LEFT);
    break;
  case 124:
    picker_key(K_RIGHT);
    break;
  case 125:
    picker_key(K_DOWN);
    break;
  case 126:
    picker_key(K_UP);
    break;
  }
}
- (void)drawRect:(NSRect)bounds {
  (void)bounds;
  const NSRect *rects;
  NSInteger count;
  [self getRectsBeingDrawn:&rects count:&count];
  CGContextRef ctx = NSGraphicsContext.currentContext.CGContext;
  CGDataProviderRef dp =
      CGDataProviderCreateWithData(NULL, picker.pixels, (size_t)picker.width * picker.height * 4, NULL);
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGImageRef all = dp && cs ? CGImageCreate(picker.width, picker.height, 8, 32, picker.width * 4, cs,
                                            kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaNoneSkipFirst, dp,
                                            NULL, false, kCGRenderingIntentDefault)
                            : NULL;
  if (!all) {
    if (cs)
      CGColorSpaceRelease(cs);
    if (dp)
      CGDataProviderRelease(dp);
    picker_finish(-1);
    return;
  }
  Box b = picker_box(box);
  CGContextSetInterpolationQuality(ctx, kCGInterpolationNone);
  CGContextTranslateCTM(ctx, 0, self.bounds.size.height), CGContextScaleCTM(ctx, 1, -1);
  for (NSInteger i = 0; i < count; i++) {
    NSRect dirty = rects[i];
    CGRect src = CGRectMake(b.x + dirty.origin.x * picker.scale, b.y + dirty.origin.y * picker.scale,
                            dirty.size.width * picker.scale, dirty.size.height * picker.scale);
    CGImageRef part = CGImageCreateWithImageInRect(all, CGRectIntegral(src));
    if (!part) {
      picker_finish(-1);
      break;
    }
    CGContextDrawImage(ctx,
                       CGRectMake(dirty.origin.x, self.bounds.size.height - dirty.origin.y - dirty.size.height,
                                  dirty.size.width, dirty.size.height),
                       part);
    CGImageRelease(part);
  }
  CGImageRelease(all), CGColorSpaceRelease(cs), CGDataProviderRelease(dp);
}
@end

static uint32_t mac_picker_color(NSColor *color, uint32_t background) {
  NSColor *rgb = [color colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
  if (!rgb)
    return background;
  CGFloat r, g, b, a;
  [rgb getRed:&r green:&g blue:&b alpha:&a];
  uint32_t result = 0;
  CGFloat values[] = {r, g, b};
  for (int i = 0; i < 3; i++) {
    unsigned shift = 16 - 8 * i;
    CGFloat v = 255 * values[i] * a + ((background >> shift) & 255) * (1 - a);
    result |= (uint32_t)lround(fmin(255, fmax(0, v))) << shift;
  }
  return result;
}

static bool mac_picker_font(PickerFont *atlas, double scale) {
  NSFont *menu = [NSFont menuFontOfSize:0];
  NSFont *font = [NSFontManager.sharedFontManager convertFont:menu toSize:menu.pointSize * scale];
  if (!font)
    return false;
  NSDictionary *attributes = @{NSFontAttributeName : font, NSForegroundColorAttributeName : NSColor.whiteColor};
  int cell = 1, height = ceil(font.ascender - font.descender + font.leading) + 2;
  for (int i = 0; i < PICKER_GLYPHS; i++) {
    NSString *letter = [NSString stringWithFormat:@"%c", i + ' '];
    atlas->advance[i] = hi(1, ceil([letter sizeWithAttributes:attributes].width));
    cell = hi(cell, atlas->advance[i]);
  }
  if (!picker_font_alloc(atlas, cell, height))
    return false;
  size_t width = (size_t)cell * PICKER_GLYPHS;
  CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
  CGContextRef context = CGBitmapContextCreate(atlas->pixels, width, height, 8, width * 4, colors,
                                               kCGBitmapByteOrder32Host | kCGImageAlphaNoneSkipFirst);
  CGColorSpaceRelease(colors);
  if (!context)
    return false;
  [NSGraphicsContext saveGraphicsState];
  NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:context flipped:NO];
  CGContextSetShouldSmoothFonts(context, false);
  for (int i = 0; i < PICKER_GLYPHS; i++) {
    NSString *letter = [NSString stringWithFormat:@"%c", i + ' '];
    [letter drawAtPoint:NSMakePoint(i * cell, 1) withAttributes:attributes];
  }
  [NSGraphicsContext restoreGraphicsState];
  CGContextRelease(context);
  return true;
}

static void mac_picker_style(void) {
  picker_set_motion(!NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion);
  [NSApp.effectiveAppearance performAsCurrentDrawingAppearance:^{
    uint32_t panel = mac_picker_color(NSColor.windowBackgroundColor, 0x808080);
    uint32_t ink = mac_picker_color(NSColor.labelColor, panel);
    uint32_t edge = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast
                        ? ink
                        : mac_picker_color(NSColor.gridColor, panel);
    picker_set_style((PickerStyle){panel, edge, ink, mac_picker_color(NSColor.controlAccentColor, ink)},
                     mac_picker_font);
  }];
}

static bool mac_overlay(void) {
  [NSApplication sharedApplication];
  [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
  [NSApp finishLaunching];
  NSArray<NSScreen *> *screens = NSScreen.screens;
  if (!screens.count)
    return false;
  mac_picker_style();
  NSMutableArray<PstPanel *> *windows = [NSMutableArray array];
  PstPanel *key = nil;
  CGFloat top =
      screens[0].frame.size.height; // Cocoa measures vertical position upward from the bottom of the main display.
  NSPoint m = NSEvent.mouseLocation;
  picker_move((m.x - picker.view.x) * picker.scale, (top - m.y - picker.view.y) * picker.scale);
  picker_draw(), picker.damage.n = 0; // Prepare the first complete frame before showing any picker panel.
  for (NSScreen *screen in screens) {
    NSRect f = screen.frame;
    PstPanel *w =
        [[PstPanel alloc] initWithContentRect:f
                                    styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                      backing:NSBackingStoreBuffered
                                        defer:NO];
    PstView *v = [[PstView alloc] initWithFrame:(NSRect){NSZeroPoint, f.size}];
    v->box = (Box){f.origin.x, top - f.origin.y - f.size.height, f.size.width, f.size.height};
    w.contentView = v, w.level = NSScreenSaverWindowLevel, w.opaque = YES, w.hasShadow = NO;
    w.colorSpace =
        NSColorSpace.sRGBColorSpace; // The window server converts the sRGB preview to the display color space.
    w.acceptsMouseMovedEvents = YES, w.releasedWhenClosed = NO, w.hidesOnDeactivate = NO;
    w.animationBehavior = NSWindowAnimationBehaviorNone;
    w.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary |
                           NSWindowCollectionBehaviorStationary |
                           NSWindowCollectionBehaviorIgnoresCycle; // This panel stays outside normal window tiling.
    if (@available(macOS 13.0, *))
      w.collectionBehavior |= NSWindowCollectionBehaviorCanJoinAllApplications;
    [w setFrame:f display:NO];
    [w makeFirstResponder:v];
    if (NSMouseInRect(m, f, NO))
      key = w;
    [windows addObject:w];
  }
  if (!key)
    key = windows.firstObject;
  for (PstPanel *w in windows)
    if (w != key)
      [w orderFrontRegardless];
  [key makeKeyAndOrderFront:nil];
  [NSCursor.crosshairCursor set];
  unsigned events = 0;
  while (!picker.done)
    @autoreleasepool {
      if (stop_picker && stop_picker()) {
        picker_finish(PICK_CANCEL);
        break;
      }
      int wait = picker_motion_ms();
      if (wait < 0 && stop_picker)
        wait = 80;
      NSEvent *e = [NSApp
          nextEventMatchingMask:NSEventMaskAny
                      untilDate:wait < 0 ? NSDate.distantFuture : [NSDate dateWithTimeIntervalSinceNow:wait / 1000.0]
                         inMode:NSDefaultRunLoopMode
                        dequeue:YES];
      if (e)
        [NSApp sendEvent:e];
      picker_tick();
      if (events < PICKER_EVENT_BATCH)
        events++;
      if (picker.dirty && !picker.done &&
          (events == PICKER_EVENT_BATCH || ![NSApp nextEventMatchingMask:NSEventMaskAny
                                                               untilDate:NSDate.distantPast
                                                                  inMode:NSDefaultRunLoopMode
                                                                 dequeue:NO])) {
        events = 0;
        picker_draw();
        for (NSWindow *w in windows) {
          PstView *v = w.contentView;
          Box wb = picker_box(v->box);
          for (int i = 0; i < picker.damage.n; i++) {
            Box d = meet(picker.damage.r[i], wb);
            if (!empty(d))
              [v setNeedsDisplayInRect:NSMakeRect((d.x - wb.x) / picker.scale, (d.y - wb.y) / picker.scale,
                                                  d.w / picker.scale, d.h / picker.scale)];
          }
          [w displayIfNeeded];
        }
        picker.damage.n = 0;
      }
    }
  for (NSWindow *w in windows)
    [w orderOut:nil];
  [NSApp nextEventMatchingMask:NSEventMaskAny
                     untilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]
                        inMode:NSDefaultRunLoopMode
                       dequeue:NO];
  return true;
}

static void mac_info(void) {
  printf("%sScreen Recording %s\n", lab("access"), CGPreflightScreenCaptureAccess() ? "granted" : "not granted");
  for (NSScreen *s in NSScreen.screens) {
    CGDirectDisplayID did = [s.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(did);
    CGRect b = CGDisplayBounds(did);
    CFStringRef space = CGColorSpaceCopyName(s.colorSpace.CGColorSpace);
    printf("%s%s: %.0fx%.0f%+.0f%+.0f pt, %zux%zu px @%.3gx, %.0f Hz, %s%s%s\n", s.localizedName.UTF8String,
           CGDisplayIsMain(did) ? " (main)" : "", b.size.width, b.size.height, b.origin.x, b.origin.y,
           mode ? CGDisplayModeGetPixelWidth(mode) : 0, mode ? CGDisplayModeGetPixelHeight(mode) : 0,
           s.backingScaleFactor, mode ? CGDisplayModeGetRefreshRate(mode) : 0,
           space ? [(__bridge NSString *)space UTF8String] : "unknown color space",
           s.maximumPotentialExtendedDynamicRangeColorComponentValue > 1 ? ", HDR" : "",
           CGDisplayRotation(did) ? ", rotated" : "");
    if (space)
      CFRelease(space);
    if (mode)
      CGDisplayModeRelease(mode);
  }
}

static const Backend *const backends[] = {&(Backend){.name = "ScreenCaptureKit",
                                                     .init = mac_init,
                                                     .screens = mac_screens,
                                                     .windows = mac_windows,
                                                     .focused = mac_focused,
                                                     .grab = mac_grab,
                                                     .picker_frame = mac_picker_frame,
                                                     .overlay = mac_overlay,
                                                     .info = mac_info},
                                          NULL};

static bool os_encode(int fmt, const Image *im, int q, Buf *out) {
  NSString *uti = fmt == PNG   ? @"public.png"
                  : fmt == JPG ? @"public.jpeg"
                  : fmt == JXL ? @"public.jpeg-xl"
                               : @"public.avif";
  if ((fmt == AVIF || fmt == JXL) && q >= 100)
    return false; // Exact lossless mode uses the dedicated AVIF or JPEG XL encoder.
  NSMutableData *data = [NSMutableData data];
  CGImageDestinationRef dst =
      CGImageDestinationCreateWithData((__bridge CFMutableDataRef)data, (__bridge CFStringRef)uti, 1, NULL);
  if (!dst)
    return false;
  CGDataProviderRef dp = CGDataProviderCreateWithData(NULL, im->rgb, (size_t)im->w * im->h * 3, NULL);
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGImageRef img = dp && cs ? CGImageCreate(im->w, im->h, 8, 24, im->w * 3, cs, (CGBitmapInfo)kCGImageAlphaNone, dp,
                                            NULL, false, kCGRenderingIntentDefault)
                            : NULL;
  if (!img) {
    CFRelease(dst);
    if (cs)
      CGColorSpaceRelease(cs);
    if (dp)
      CGDataProviderRelease(dp);
    return false;
  }
  NSDictionary *props = @{(id)kCGImageDestinationLossyCompressionQuality : @(q / 100.0)};
  CGImageDestinationAddImage(dst, img, (__bridge CFDictionaryRef)props);
  bool ok = CGImageDestinationFinalize(dst);
  if (ok)
    put(out, data.bytes, data.length);
  CFRelease(dst), CGImageRelease(img), CGColorSpaceRelease(cs), CGDataProviderRelease(dp);
  return ok;
}

static const char *clip_method(void) { return "NSPasteboard"; }

static bool clip(const Buf *data, const char *mime, const Image *im) {
  (void)im;
  NSDictionary *types = @{
    @"image/png" : NSPasteboardTypePNG,
    @"image/jpeg" : @"public.jpeg",
    @"image/jxl" : @"public.jpeg-xl",
    @"image/avif" : @"public.avif",
    @"image/webp" : @"org.webmproject.webp",
    @"image/heic" : @"public.heic",
    @"image/tiff" : NSPasteboardTypeTIFF,
    @"image/bmp" : @"com.microsoft.bmp",
    @"image/gif" : @"com.compuserve.gif",
    @"text/plain;charset=utf-8" : NSPasteboardTypeString
  };
  NSString *type = types[@(mime)] ?: @(mime);
  NSPasteboard *pb = NSPasteboard.generalPasteboard;
  [pb clearContents];
  bool ok = [pb setData:[NSData dataWithBytes:data->p length:data->n] forType:type];
  Buf png = {0};
  if (ok && im && ![type isEqual:NSPasteboardTypePNG] &&
      os_encode(PNG, im, 100, &png)) // PNG gives paste targets an additional widely supported representation.
    [pb setData:[NSData dataWithBytes:png.p length:png.n] forType:NSPasteboardTypePNG];
  free(png.p);
  return ok;
}

#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <initguid.h>
#include <dwmapi.h>
#include <fcntl.h>
#include <io.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 2
#endif

static const char *const OS_CODEC = "WIC";
DEFINE_GUID(PST_ContainerFormatJpegXL, 0xfec14e3f, 0x427a, 0x4736, 0xaa, 0xe6, 0x27, 0xed, 0x84, 0xf6, 0x93, 0x22);

static bool win_init(void) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  CoInitializeEx(NULL, COINIT_MULTITHREADED);
  _setmode(_fileno(stdout), _O_BINARY);
  return true;
}

typedef struct {
  void *out;
  int n, max;
} List;

static BOOL CALLBACK on_monitor(HMONITOR m, HDC dc, LPRECT r, LPARAM p) {
  List *l = (List *)p;
  Box *out = l->out;
  MONITORINFO mi = {.cbSize = sizeof mi};
  (void)dc;
  if (l->n == l->max)
    return FALSE;
  out[l->n] = (Box){r->left, r->top, r->right - r->left, r->bottom - r->top};
  if (GetMonitorInfoW(m, &mi) && mi.dwFlags & MONITORINFOF_PRIMARY) { // Screen zero is always the primary monitor.
    Box t = out[0];
    out[0] = out[l->n], out[l->n] = t;
  }
  l->n++;
  return TRUE;
}

static int win_screens(Box *out, int max) {
  List l = {out, 0, max};
  EnumDisplayMonitors(NULL, NULL, on_monitor, (LPARAM)&l);
  return l.n;
}

static Box win_clip(Box r, RECT wr) {
  int64_t width = (int64_t)wr.right - wr.left, height = (int64_t)wr.bottom - wr.top;
  int64_t x0 = (int64_t)r.x - wr.left, y0 = (int64_t)r.y - wr.top;
  int64_t x1 = x0 + r.w, y1 = y0 + r.h;
  x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
  x1 = x1 > width ? width : x1, y1 = y1 > height ? height : y1;
  if (x1 <= x0 || y1 <= y0 || x0 > INT_MAX || y0 > INT_MAX)
    return (Box){0};
  return (Box){(int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0)};
}

static BOOL CALLBACK on_window(HWND h, LPARAM p) {
  List *l = (List *)p;
  Win *w = (Win *)l->out + l->n;
  DWORD cloaked = 0;
  RECT r;
  wchar_t title[200], exe[MAX_PATH] = L"";
  DWORD pid = 0, size = MAX_PATH;
  if (l->n == l->max)
    return FALSE;
  if (!IsWindowVisible(h) || IsIconic(h) || h == GetShellWindow() || !GetWindowTextW(h, title, 200))
    return TRUE;
  DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
  if (cloaked)
    return TRUE;
  GetWindowThreadProcessId(h, &pid);
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (proc)
    QueryFullProcessImageNameW(proc, 0, exe, &size), CloseHandle(proc);
  wchar_t *base = wcsrchr(exe, L'\\') ? wcsrchr(exe, L'\\') + 1 : exe, *ext = wcsrchr(base, L'.');
  if (ext)
    *ext = 0;
  char app[MAX_PATH * 3] = "", text[200 * 3] = ""; // UTF-8 needs at most three bytes per UTF-16 code unit.
  if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, base, -1, app, sizeof app, NULL, NULL))
    app[0] = 0;
  if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, title, -1, text, sizeof text, NULL, NULL))
    text[0] = 0;
  snprintf(w->title, sizeof w->title, "%s: %s", app, text);
  RECT full;
  bool has_full = GetWindowRect(h, &full);
  if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) {
    if (!has_full)
      return TRUE;
    r = full;
  }
  int64_t width = (int64_t)r.right - r.left, height = (int64_t)r.bottom - r.top;
  if (width <= 0 || height <= 0 || width > INT_MAX || height > INT_MAX)
    return TRUE;
  w->id = (intptr_t)h, w->r = (Box){r.left, r.top, (int)width, (int)height};
  Box crop = has_full ? win_clip(w->r, full) : (Box){0};
  w->pixel_w = crop.w, w->pixel_h = crop.h;
  l->n++;
  return TRUE;
}

static int win_windows(Win *out, int max) {
  List l = {out, 0, max};
  EnumWindows(on_window, (LPARAM)&l);
  return l.n;
}

static int64_t win_focused(void) { return (intptr_t)GetForegroundWindow(); }

static void draw_cursor(HDC dc, int ox, int oy) {
  CURSORINFO ci = {.cbSize = sizeof ci};
  ICONINFO ii;
  if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !GetIconInfo(ci.hCursor, &ii))
    return;
  DrawIconEx(dc, ci.ptScreenPos.x - (int)ii.xHotspot - ox, ci.ptScreenPos.y - (int)ii.yHotspot - oy, ci.hCursor, 0, 0,
             0, NULL, DI_NORMAL);
  if (ii.hbmMask)
    DeleteObject(ii.hbmMask);
  if (ii.hbmColor)
    DeleteObject(ii.hbmColor);
}

// PrintWindow can render a covered window, whereas regions use visible screen pixels.
static bool win_grab(Box r, int64_t win, Image *out) {
  HWND hwnd = (HWND)(intptr_t)win;
  RECT wr = {r.x, r.y, r.x + r.w, r.y + r.h};
  if (hwnd && !GetWindowRect(hwnd, &wr))
    return false;
  int64_t width = (int64_t)wr.right - wr.left, height = (int64_t)wr.bottom - wr.top;
  if (width <= 0 || height <= 0 || width > INT_MAX / 4 || height > INT_MAX || !image_bytes_ok(width, height, 4))
    return false;
  int w = (int)width, h = (int)height;
  Box sub = win_clip(r, wr);
  if (empty(sub))
    return false;
  HDC screen = GetDC(NULL);
  if (!screen)
    return false;
  HDC mem = CreateCompatibleDC(screen);
  if (!mem)
    return ReleaseDC(NULL, screen), false;
  BITMAPINFO bi = {
      .bmiHeader = {.biSize = sizeof bi.bmiHeader, .biWidth = w, .biHeight = -h, .biPlanes = 1, .biBitCount = 32}};
  void *px;
  HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &px, NULL, 0);
  if (!bmp)
    return DeleteDC(mem), ReleaseDC(NULL, screen), false;
  HGDIOBJ old = SelectObject(mem, bmp);
  if (!old || old == HGDI_ERROR)
    return DeleteObject(bmp), DeleteDC(mem), ReleaseDC(NULL, screen), false;
  bool printed = hwnd && PrintWindow(hwnd, mem, PW_RENDERFULLCONTENT);
  if (hwnd && !printed)
    note("window capture failed; copying visible pixels from the screen");
  bool ok = printed || BitBlt(mem, 0, 0, w, h, screen, wr.left, wr.top, SRCCOPY | CAPTUREBLT);
  if (ok && opt.cursor)
    draw_cursor(mem, wr.left, wr.top);
  GdiFlush();
  if (ok)
    *out = take(sub.w, sub.h, (uint8_t *)px + ((size_t)sub.y * w + sub.x) * 4, (ptrdiff_t)w * 4, true);
  SelectObject(mem, old), DeleteObject(bmp), DeleteDC(mem), ReleaseDC(NULL, screen);
  return ok;
}

static LRESULT CALLBACK overlay_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
  int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
  switch (m) {
  case WM_SETCURSOR:
    SetCursor(LoadCursor(NULL, IDC_CROSS));
    return TRUE;
  case WM_MOUSEMOVE:
    picker_move(x, y);
    break;
  case WM_LBUTTONDOWN:
    SetCapture(h), picker_move(x, y), picker_press();
    break;
  case WM_LBUTTONUP:
    ReleaseCapture(), picker_move(x, y), picker_release();
    break;
  case WM_RBUTTONDOWN:
  case WM_CLOSE:
    picker_key(K_ESC);
    break;
  case WM_KEYDOWN:
    if ((lp & (1L << 30)) && (wp < VK_LEFT || wp > VK_DOWN))
      break;
    picker_key(wp == VK_ESCAPE   ? K_ESC
               : wp == VK_RETURN ? K_ENTER
               : wp == VK_SPACE  ? K_SPACE
               : wp == VK_LEFT   ? K_LEFT
               : wp == VK_RIGHT  ? K_RIGHT
               : wp == VK_UP     ? K_UP
               : wp == VK_DOWN   ? K_DOWN
                                 : 0);
    break;
  case WM_ERASEBKGND:
    return 1;
  case WM_TIMER:
    picker_tick();
    break;
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT r = ps.rcPaint;
    BITMAPINFO bi = {.bmiHeader = {.biSize = sizeof bi.bmiHeader,
                                   .biWidth = picker.width,
                                   .biHeight = -picker.height,
                                   .biPlanes = 1,
                                   .biBitCount = 32}};
    StretchDIBits(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, r.left, r.top, r.right - r.left,
                  r.bottom - r.top, picker.pixels, &bi, DIB_RGB_COLORS, SRCCOPY);
    EndPaint(h, &ps);
    return 0;
  }
  default:
    return DefWindowProcW(h, m, wp, lp);
  }
  if (picker.dirty && !picker.done) { // Coalesce queued input before repainting changed regions.
    picker_draw();
    for (int i = 0; i < picker.damage.n; i++) {
      Box d = picker.damage.r[i];
      InvalidateRect(h, &(RECT){d.x, d.y, d.x + d.w, d.y + d.h}, FALSE);
    }
    picker.damage.n = 0;
  }
  return 0;
}

static bool win_picker_font(PickerFont *font, double scale) {
  UINT dpi = lround(96 * scale);
  NONCLIENTMETRICSW metrics = {.cbSize = sizeof metrics};
  if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0, dpi))
    return false;
  metrics.lfMessageFont.lfQuality = ANTIALIASED_QUALITY;
  HDC dc = CreateCompatibleDC(NULL);
  HFONT face = dc ? CreateFontIndirectW(&metrics.lfMessageFont) : NULL;
  HGDIOBJ old_font = face ? SelectObject(dc, face) : NULL;
  TEXTMETRICW tm;
  int advances[PICKER_GLYPHS], cell = 0;
  bool ok = old_font && GetTextMetricsW(dc, &tm) && GetCharWidth32W(dc, ' ', ' ' + PICKER_GLYPHS - 1, advances);
  if (ok)
    for (int i = 0; i < PICKER_GLYPHS; i++)
      cell = hi(cell, advances[i] + tm.tmOverhang);
  uint32_t *bits = NULL;
  BITMAPINFO bi = {
      .bmiHeader = {.biSize = sizeof bi.bmiHeader, .biWidth = PICKER_GLYPHS * cell, .biPlanes = 1, .biBitCount = 32}};
  HBITMAP bmp = NULL;
  if (ok) {
    bi.bmiHeader.biHeight = -tm.tmHeight;
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
  }
  HGDIOBJ old_bmp = bmp ? SelectObject(dc, bmp) : NULL;
  ok = old_bmp && picker_font_alloc(font, cell, tm.tmHeight);
  if (ok) {
    size_t bytes = (size_t)bi.bmiHeader.biWidth * tm.tmHeight * sizeof *bits;
    memset(bits, 0, bytes);
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, TRANSPARENT);
    for (int i = 0; ok && i < PICKER_GLYPHS; i++) {
      WCHAR ch = ' ' + i;
      RECT clip = {i * cell, 0, (i + 1) * cell, tm.tmHeight};
      ok = ExtTextOutW(dc, clip.left, 0, ETO_CLIPPED, &clip, &ch, 1, NULL);
      font->advance[i] = advances[i];
    }
    if (ok && GdiFlush())
      memcpy(font->pixels, bits, bytes);
    else
      ok = false;
  }
  if (old_bmp)
    SelectObject(dc, old_bmp);
  if (bmp)
    DeleteObject(bmp);
  if (old_font)
    SelectObject(dc, old_font);
  if (face)
    DeleteObject(face);
  if (dc)
    DeleteDC(dc);
  return ok;
}

static uint32_t win_picker_color(int role) {
  COLORREF c = GetSysColor(role);
  return (uint32_t)GetRValue(c) << 16 | (uint32_t)GetGValue(c) << 8 | GetBValue(c);
}

static PickerStyle win_picker_style(void) {
  HIGHCONTRASTW hc = {.cbSize = sizeof hc};
  if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && hc.dwFlags & HCF_HIGHCONTRASTON)
    return (PickerStyle){.panel = win_picker_color(COLOR_WINDOW),
                         .border = win_picker_color(COLOR_WINDOWTEXT),
                         .text = win_picker_color(COLOR_WINDOWTEXT),
                         .accent = win_picker_color(COLOR_HIGHLIGHT)};
  DWORD light = 1, size = sizeof light;
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
               L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &size);
  if (!light)
    return (PickerStyle){.panel = 0x202020, .border = 0x707070, .text = 0xffffff, .accent = 0x60cdff};
  return (PickerStyle){.panel = win_picker_color(COLOR_WINDOW),
                       .border = win_picker_color(COLOR_3DSHADOW),
                       .text = win_picker_color(COLOR_WINDOWTEXT),
                       .accent = win_picker_color(COLOR_HIGHLIGHT)};
}

static BOOL CALLBACK win_picker_monitor(HMONITOR monitor, HDC dc, LPRECT r, LPARAM data) {
  (void)dc, (void)data;
  UINT dpi, dpi_y;
  if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &dpi_y)))
    picker_set_screen_scale((Box){r->left, r->top, r->right - r->left, r->bottom - r->top}, dpi / 96.0);
  return TRUE;
}

static bool win_overlay(void) {
  WNDCLASSW wc = {.lpfnWndProc = overlay_proc, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"pst-picker"};
  RegisterClassW(&wc);
  HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"pst", WS_POPUP, picker.view.x,
                           picker.view.y, picker.view.w, picker.view.h, NULL, NULL, wc.hInstance, NULL);
  if (!h)
    return false;
  picker_set_style(win_picker_style(), win_picker_font);
  BOOL animate = TRUE;
  if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0))
    picker_set_motion(animate);
  EnumDisplayMonitors(NULL, NULL, win_picker_monitor, 0);
  POINT p = {picker.view.x, picker.view.y};
  GetCursorPos(&p);
  picker_move(p.x - picker.view.x, p.y - picker.view.y);
  picker_draw(), picker.damage.n = 0;
  ShowWindow(h, SW_SHOW);
  if (!SetForegroundWindow(h)) { // Temporarily share the foreground thread's input queue to acquire focus.
    DWORD fg = GetWindowThreadProcessId(GetForegroundWindow(), NULL), me = GetCurrentThreadId();
    AttachThreadInput(me, fg, TRUE), SetForegroundWindow(h), AttachThreadInput(me, fg, FALSE);
  }
  SetFocus(h);
  BOOL result = 1;
  bool pulse_timer = false;
  unsigned events = 0;
  if (stop_picker && !SetTimer(h, 1, 80, NULL)) {
    DestroyWindow(h);
    return false;
  }
  for (MSG msg; !picker.done && (result = GetMessageW(&msg, NULL, 0, 0)) > 0;) {
    if (stop_picker && stop_picker()) {
      picker_finish(PICK_CANCEL);
      break;
    }
    TranslateMessage(&msg), DispatchMessageW(&msg);
    bool pulsing = picker_motion_ms() >= 0;
    if (pulsing && !pulse_timer) {
      pulse_timer = SetTimer(h, 2, 16, NULL) != 0;
      if (!pulse_timer)
        picker_set_motion(false);
    } else if (!pulsing && pulse_timer) {
      KillTimer(h, 2);
      pulse_timer = false;
    }
    if (++events == PICKER_EVENT_BATCH && !picker.done)
      events = 0, UpdateWindow(h);
  }
  DestroyWindow(h);
  return result >= 0 && picker.done;
}

static BOOL CALLBACK on_monitor_info(HMONITOR m, HDC dc, LPRECT r, LPARAM p) {
  MONITORINFOEXA mi = {.cbSize = sizeof mi};
  DEVMODEA dm = {.dmSize = sizeof dm};
  UINT dpi = 96, dpi_y;
  (void)dc, (void)r, (void)p;
  GetMonitorInfoA(m, (MONITORINFO *)&mi);
  EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm);
  GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dpi, &dpi_y);
  RECT b = mi.rcMonitor;
  printf("%s%s%s: %ldx%ld%+ld%+ld px, %u%% scale, %lu Hz, %lu bpp%s\n", lab("display"), mi.szDevice,
         mi.dwFlags & MONITORINFOF_PRIMARY ? " (primary)" : "", b.right - b.left, b.bottom - b.top, b.left, b.top,
         dpi * 100 / 96, dm.dmDisplayFrequency, dm.dmBitsPerPel, dm.dmDisplayOrientation ? ", rotated" : "");
  return TRUE;
}

static void win_info(void) { EnumDisplayMonitors(NULL, NULL, on_monitor_info, 0); }

static const Backend *const backends[] = {&(Backend){.name = "GDI",
                                                     .init = win_init,
                                                     .screens = win_screens,
                                                     .windows = win_windows,
                                                     .focused = win_focused,
                                                     .grab = win_grab,
                                                     .overlay = win_overlay,
                                                     .info = win_info},
                                          NULL};

static bool os_encode(int fmt, const Image *im, int q, Buf *out) {
  const GUID *container[] = {[PNG] = &GUID_ContainerFormatPng,
                             [JPG] = &GUID_ContainerFormatJpeg,
                             [JXL] = &PST_ContainerFormatJpegXL,
                             [AVIF] = NULL};
  if (!container[fmt] || (fmt == JXL && q >= 100))
    return false;
  if (im->w <= 0 || im->h <= 0 || im->w > INT_MAX / 3 || (size_t)im->h > UINT_MAX / ((size_t)im->w * 3))
    return false;
  size_t n = (size_t)im->w * im->h * 3;
  uint8_t *bgr = xalloc(NULL, n);
  for (size_t i = 0; i < n; i += 3)
    bgr[i] = im->rgb[i + 2], bgr[i + 1] = im->rgb[i + 1], bgr[i + 2] = im->rgb[i];
  IWICImagingFactory *factory = NULL;
  IWICBitmapEncoder *enc = NULL;
  IWICBitmapFrameEncode *frame = NULL;
  IPropertyBag2 *bag = NULL;
  IStream *stream = NULL;
  WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
  HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                                (void **)&factory);
  if (SUCCEEDED(hr))
    hr = CreateStreamOnHGlobal(NULL, TRUE, &stream);
  if (SUCCEEDED(hr))
    hr = IWICImagingFactory_CreateEncoder(factory, container[fmt], NULL, &enc);
  if (SUCCEEDED(hr))
    hr = IWICBitmapEncoder_Initialize(enc, stream, WICBitmapEncoderNoCache);
  if (SUCCEEDED(hr))
    hr = IWICBitmapEncoder_CreateNewFrame(enc, &frame, &bag);
  if (SUCCEEDED(hr) && fmt != PNG) {
    PROPBAG2 names[2] = {{.pstrName = L"ImageQuality"}, {.pstrName = L"JpegYCrCbSubsampling"}};
    VARIANT vals[2];
    VariantInit(&vals[0]), VariantInit(&vals[1]);
    vals[0].vt = VT_R4, vals[0].fltVal = q / 100.f;
    vals[1].vt = VT_UI1, vals[1].bVal = WICJpegYCrCbSubsampling444;
    IPropertyBag2_Write(bag, fmt == JPG ? 2 : 1, names, vals);
  }
  if (SUCCEEDED(hr))
    hr = IWICBitmapFrameEncode_Initialize(frame, bag);
  if (SUCCEEDED(hr))
    hr = IWICBitmapFrameEncode_SetSize(frame, im->w, im->h);
  if (SUCCEEDED(hr))
    hr = IWICBitmapFrameEncode_SetPixelFormat(frame, &pf);
  if (SUCCEEDED(hr) && !IsEqualGUID(&pf, &GUID_WICPixelFormat24bppBGR))
    hr = E_FAIL;
  if (SUCCEEDED(hr))
    hr = IWICBitmapFrameEncode_WritePixels(frame, im->h, im->w * 3, n, bgr);
  if (SUCCEEDED(hr))
    hr = IWICBitmapFrameEncode_Commit(frame);
  if (SUCCEEDED(hr))
    hr = IWICBitmapEncoder_Commit(enc);
  HGLOBAL g;
  STATSTG st;
  if (SUCCEEDED(hr))
    hr = IStream_Stat(stream, &st, STATFLAG_NONAME);
  if (SUCCEEDED(hr))
    hr = GetHGlobalFromStream(stream, &g);
  if (SUCCEEDED(hr)) {
    void *p = GlobalLock(g);
    if (!p || st.cbSize.QuadPart > SIZE_MAX || st.cbSize.QuadPart > GlobalSize(g))
      hr = E_FAIL;
    else
      put(out, p, (size_t)st.cbSize.QuadPart);
    if (p)
      GlobalUnlock(g);
  }
  if (bag)
    IPropertyBag2_Release(bag);
  if (frame)
    IWICBitmapFrameEncode_Release(frame);
  if (enc)
    IWICBitmapEncoder_Release(enc);
  if (stream)
    IStream_Release(stream);
  if (factory)
    IWICImagingFactory_Release(factory);
  free(bgr);
  return SUCCEEDED(hr);
}

static bool clip_set(UINT format, const void *data, size_t n) {
  HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n);
  void *p = g ? GlobalLock(g) : NULL;
  if (!p)
    return g && GlobalFree(g), false;
  memcpy(p, data, n);
  GlobalUnlock(g);
  if (SetClipboardData(format, g))
    return true;
  GlobalFree(g);
  return false;
}

static const char *clip_method(void) { return "Win32 clipboard"; }

static bool
clip_open(void) { // Clipboard updates require a window owner and may briefly contend with clipboard managers.
  static HWND owner;
  if (!owner)
    owner = CreateWindowExA(0, "STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
  for (int i = 0; i < 20; i++, Sleep(10))
    if (OpenClipboard(owner))
      return EmptyClipboard() || (CloseClipboard(), false);
  return false;
}

// The clipboard offers a bottom-up BGRX DIB alongside the encoded image.
static bool clip(const Buf *data, const char *mime, const Image *im) {
  if (!im) {
    wchar_t w[256];
    if (!data->n || data->n > INT_MAX)
      return false;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)data->p, (int)data->n, w, 255);
    if (!n)
      return false;
    w[n] = 0;
    if (!clip_open())
      return false;
    bool ok = clip_set(CF_UNICODETEXT, w, (n + 1) * sizeof *w);
    CloseClipboard();
    return ok;
  }
  if (im->w <= 0 || im->h <= 0 || im->w > INT_MAX / 4 ||
      (size_t)im->h > (SIZE_MAX - sizeof(BITMAPINFOHEADER)) / ((size_t)im->w * 4))
    return false;
  size_t n = sizeof(BITMAPINFOHEADER) + (size_t)im->w * im->h * 4;
  BITMAPINFOHEADER *dib = xalloc(NULL, n);
  *dib =
      (BITMAPINFOHEADER){.biSize = sizeof *dib, .biWidth = im->w, .biHeight = im->h, .biPlanes = 1, .biBitCount = 32};
  uint8_t *d = (uint8_t *)(dib + 1);
  for (int y = im->h; y--;)
    for (const uint8_t *s = im->rgb + (size_t)y * im->w * 3, *e = s + im->w * 3; s < e; s += 3, d += 4)
      d[0] = s[2], d[1] = s[1], d[2] = s[0], d[3] = 255;
  bool open = clip_open(), ok = open && clip_set(CF_DIB, dib, n);
  if (ok)
    clip_set(RegisterClipboardFormatA(!strcmp(mime, "image/png") ? "PNG" : mime), data->p, data->n);
  if (open)
    CloseClipboard();
  free(dib);
  return ok;
}

#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

static const char *const OS_CODEC = NULL;
static bool os_encode(int fmt, const Image *im, int q, Buf *out) {
  return (void)fmt, (void)im, (void)q, (void)out, false;
}

#ifdef HAVE_WAYLAND
#include "../common/wayland_clipboard.h"

static const struct wl_interface *nil[8];
#define TYPES(...) ((const struct wl_interface *[]){__VA_ARGS__})
#define M(messages) sizeof messages / sizeof *messages, messages
#define NONE 0, NULL
#define IFACE(var, name, ver, req, ev) static const struct wl_interface var = {name, ver, req, ev}

static const struct wl_interface layer_surface_iface, shape_device_iface, xdg_output_iface, sc_frame_iface,
    source_iface, session_iface, cframe_iface, ext_top_iface, wlr_top_iface;

static const struct wl_message xdg_mgr_req[] = {
    {"destroy", "", nil}, {"get_xdg_output", "no", TYPES(&xdg_output_iface, &wl_output_interface)}};
static const struct wl_message xdg_output_req[] = {{"destroy", "", nil}};
static const struct wl_message xdg_output_ev[] = {{"logical_position", "ii", nil},
                                                  {"logical_size", "ii", nil},
                                                  {"done", "", nil},
                                                  {"name", "2s", nil},
                                                  {"description", "2s", nil}};
static const struct wl_message sc_mgr_req[] = {
    {"capture_output", "nio", TYPES(&sc_frame_iface, NULL, &wl_output_interface)},
    {"capture_output_region", "nioiiii", TYPES(&sc_frame_iface, NULL, &wl_output_interface, NULL, NULL, NULL, NULL)},
    {"destroy", "", nil}};
static const struct wl_message sc_frame_req[] = {{"copy", "o", TYPES(&wl_buffer_interface)},
                                                 {"destroy", "", nil},
                                                 {"copy_with_damage", "2o", TYPES(&wl_buffer_interface)}};
static const struct wl_message sc_frame_ev[] = {
    {"buffer", "uuuu", nil},  {"flags", "u", nil},           {"ready", "uuu", nil},    {"failed", "", nil},
    {"damage", "2uuuu", nil}, {"linux_dmabuf", "3uuu", nil}, {"buffer_done", "3", nil}};
static const struct wl_message destroy_req[] = {{"destroy", "", nil}};
static const struct wl_message out_src_req[] = {{"create_source", "no", TYPES(&source_iface, &wl_output_interface)},
                                                {"destroy", "", nil}};
static const struct wl_message top_src_req[] = {{"create_source", "no", TYPES(&source_iface, &ext_top_iface)},
                                                {"destroy", "", nil}};
static const struct wl_message copy_mgr_req[] = {
    {"create_session", "nou", TYPES(&session_iface, &source_iface, NULL)},
    {"create_pointer_cursor_session", "noo", TYPES(NULL, &source_iface, &wl_pointer_interface)},
    {"destroy", "", nil}};
static const struct wl_message session_req[] = {{"create_frame", "n", TYPES(&cframe_iface)}, {"destroy", "", nil}};
static const struct wl_message session_ev[] = {{"buffer_size", "uu", nil},  {"shm_format", "u", nil},
                                               {"dmabuf_device", "a", nil}, {"dmabuf_format", "ua", nil},
                                               {"done", "", nil},           {"stopped", "", nil}};
static const struct wl_message cframe_req[] = {{"destroy", "", nil},
                                               {"attach_buffer", "o", TYPES(&wl_buffer_interface)},
                                               {"damage_buffer", "iiii", nil},
                                               {"capture", "", nil}};
static const struct wl_message cframe_ev[] = {{"transform", "u", nil},
                                              {"damage", "iiii", nil},
                                              {"presentation_time", "uuu", nil},
                                              {"ready", "", nil},
                                              {"failed", "u", nil}};
static const struct wl_message ext_list_req[] = {{"stop", "", nil}, {"destroy", "", nil}};
static const struct wl_message ext_list_ev[] = {{"toplevel", "n", TYPES(&ext_top_iface)}, {"finished", "", nil}};
static const struct wl_message ext_top_ev[] = {
    {"closed", "", nil}, {"done", "", nil}, {"title", "s", nil}, {"app_id", "s", nil}, {"identifier", "s", nil}};
static const struct wl_message wlr_list_req[] = {{"stop", "", nil}};
static const struct wl_message wlr_list_ev[] = {{"toplevel", "n", TYPES(&wlr_top_iface)}, {"finished", "", nil}};
static const struct wl_message wlr_top_ev[] = {{"title", "s", nil},
                                               {"app_id", "s", nil},
                                               {"output_enter", "o", TYPES(&wl_output_interface)},
                                               {"output_leave", "o", TYPES(&wl_output_interface)},
                                               {"state", "a", nil},
                                               {"done", "", nil},
                                               {"closed", "", nil},
                                               {"parent", "3?o", TYPES(&wlr_top_iface)}};
static const struct wl_message layer_shell_req[] = {
    {"get_layer_surface", "no?ous",
     TYPES(&layer_surface_iface, &wl_surface_interface, &wl_output_interface, NULL, NULL)},
    {"destroy", "3", nil}};
static const struct wl_message layer_surface_req[] = {{"set_size", "uu", nil},
                                                      {"set_anchor", "u", nil},
                                                      {"set_exclusive_zone", "i", nil},
                                                      {"set_margin", "iiii", nil},
                                                      {"set_keyboard_interactivity", "u", nil},
                                                      {"get_popup", "o", nil},
                                                      {"ack_configure", "u", nil},
                                                      {"destroy", "", nil},
                                                      {"set_layer", "2u", nil},
                                                      {"set_exclusive_edge", "5u", nil}};
static const struct wl_message layer_surface_ev[] = {{"configure", "uuu", nil}, {"closed", "", nil}};
static const struct wl_message shape_mgr_req[] = {
    {"destroy", "", nil},
    {"get_pointer", "no", TYPES(&shape_device_iface, &wl_pointer_interface)},
    {"get_tablet_tool_v2", "no", TYPES(NULL, NULL)}};
static const struct wl_message shape_device_req[] = {{"destroy", "", nil}, {"set_shape", "uu", nil}};

IFACE(layer_shell_iface, "zwlr_layer_shell_v1", 1, M(layer_shell_req), NONE);
IFACE(layer_surface_iface, "zwlr_layer_surface_v1", 1, M(layer_surface_req), M(layer_surface_ev));
IFACE(shape_mgr_iface, "wp_cursor_shape_manager_v1", 1, M(shape_mgr_req), NONE);
IFACE(shape_device_iface, "wp_cursor_shape_device_v1", 1, M(shape_device_req), NONE);
IFACE(xdg_mgr_iface, "zxdg_output_manager_v1", 3, M(xdg_mgr_req), NONE);
IFACE(xdg_output_iface, "zxdg_output_v1", 3, M(xdg_output_req), M(xdg_output_ev));
IFACE(sc_mgr_iface, "zwlr_screencopy_manager_v1", 3, M(sc_mgr_req), NONE);
IFACE(sc_frame_iface, "zwlr_screencopy_frame_v1", 3, M(sc_frame_req), M(sc_frame_ev));
IFACE(source_iface, "ext_image_capture_source_v1", 1, M(destroy_req), NONE);
IFACE(out_src_iface, "ext_output_image_capture_source_manager_v1", 1, M(out_src_req), NONE);
IFACE(top_src_iface, "ext_foreign_toplevel_image_capture_source_manager_v1", 1, M(top_src_req), NONE);
IFACE(copy_mgr_iface, "ext_image_copy_capture_manager_v1", 1, M(copy_mgr_req), NONE);
IFACE(session_iface, "ext_image_copy_capture_session_v1", 1, M(session_req), M(session_ev));
IFACE(cframe_iface, "ext_image_copy_capture_frame_v1", 1, M(cframe_req), M(cframe_ev));
IFACE(ext_list_iface, "ext_foreign_toplevel_list_v1", 1, M(ext_list_req), M(ext_list_ev));
IFACE(ext_top_iface, "ext_foreign_toplevel_handle_v1", 1, M(destroy_req), M(ext_top_ev));
IFACE(wlr_list_iface, "zwlr_foreign_toplevel_manager_v1", 3, M(wlr_list_req), M(wlr_list_ev));
IFACE(wlr_top_iface, "zwlr_foreign_toplevel_handle_v1", 3, NONE, M(wlr_top_ev));

#define REQ(p, op, iface, ...)                                                                                         \
  wl_proxy_marshal_flags((struct wl_proxy *)(p), op, iface, wl_proxy_get_version((struct wl_proxy *)(p)), 0,           \
                         __VA_ARGS__)
#define DESTROY(p, op)                                                                                                 \
  wl_proxy_marshal_flags((struct wl_proxy *)(p), op, NULL, wl_proxy_get_version((struct wl_proxy *)(p)),               \
                         WL_MARSHAL_FLAG_DESTROY, NULL)
#define LISTEN(p, fn, impl) wl_proxy_add_dispatcher((struct wl_proxy *)(p), fn, impl, NULL)
#define EVENT(name)                                                                                                    \
  static int name(const void *impl, void *proxy, uint32_t op, const struct wl_message *m, union wl_argument *a)

typedef struct {
  struct wl_output *wl;
  Box box;
  int transform, scale, pw, ph, mhz;
  char name[32], make[32], model[64];
} Output;
typedef struct {
  struct wl_proxy *proxy;
  char title[190], app_id[64];
  uint32_t id;
  bool active, ext, closed;
} Toplevel;
typedef struct {
  uint32_t fmt, w, h, stride;
  int transform;
  bool has_fmt, yinvert, offered, done, failed;
} Frame;

static struct {
  struct wl_display *dpy;
  struct wl_shm *shm;
  struct wl_seat *seat;
  struct wl_compositor *compositor;
  struct wl_proxy *xdg_mgr, *screencopy, *copy_mgr, *out_src, *top_src, *ext_list, *wlr_list, *ext_dc, *wlr_dc,
      *layer_shell, *shapes;
  Output out[16];
  Toplevel top[256], wlr_top[256];
  int nout, ntop, nwlr;
  uint32_t caps;
} wl;

EVENT(on_output) { // Prefer xdg-output coordinates when the compositor supplies them.
  Output *o = (Output *)impl;
  (void)proxy, (void)m;
  if (op == 0) {
    o->transform = a[7].i;
    snprintf(o->make, sizeof o->make, "%s", a[5].s), snprintf(o->model, sizeof o->model, "%s", a[6].s);
    if (!wl.xdg_mgr)
      o->box.x = a[0].i, o->box.y = a[1].i;
  }
  if (op == 1 && (a[0].u & 1))
    o->pw = a[1].i, o->ph = a[2].i, o->mhz = a[3].i;
  if (op == 3)
    o->scale = a[0].i;
  if (!wl.xdg_mgr && (op == 1 || op == 3)) // Derive logical dimensions from rotation and output scale.
    o->box.w = (o->transform & 1 ? o->ph : o->pw) / hi(1, o->scale),
    o->box.h = (o->transform & 1 ? o->pw : o->ph) / hi(1, o->scale);
  return 0;
}

EVENT(on_xdg_output) {
  Output *o = (Output *)impl;
  (void)proxy, (void)m;
  if (op == 0)
    o->box.x = a[0].i, o->box.y = a[1].i;
  if (op == 1)
    o->box.w = a[0].i, o->box.h = a[1].i;
  if (op == 3)
    snprintf(o->name, sizeof o->name, "%s", a[0].s);
  return 0;
}

EVENT(on_toplevel) { // Both protocols expose titles and app IDs, while wlr also reports activation.
  Toplevel *t = (Toplevel *)impl;
  bool ext = t->ext;
  (void)m, (void)proxy;
  if (op == (ext ? 0u : 6u))
    return t->closed = true, t->active = false, 0;
  if (t->closed)
    return 0;
  int title = ext ? 2 : 0, app_id = ext ? 3 : 1;
  if (op == (uint32_t)title)
    snprintf(t->title, sizeof t->title, "%s", a[0].s);
  if (op == (uint32_t)app_id)
    snprintf(t->app_id, sizeof t->app_id, "%s", a[0].s);
  if (ext && op == 4) // Hash the compositor identifier into a stable numeric window ID.
    for (const char *c = a[0].s; *c; c++)
      t->id = ((t->id ? t->id : 2166136261u) ^ (uint8_t)*c) * 16777619u & 0x7fffffff;
  if (!ext && op == 4) {
    t->active = false;
    for (size_t i = 0; a[0].a && i + sizeof(uint32_t) <= a[0].a->size; i += sizeof(uint32_t)) {
      uint32_t state;
      memcpy(&state, (uint8_t *)a[0].a->data + i, sizeof state);
      t->active |= state == 2;
    }
  }
  return 0;
}

EVENT(on_toplevel_list) {
  bool ext = impl == wl.top;
  Toplevel *list = ext ? wl.top : wl.wlr_top;
  int *n = ext ? &wl.ntop : &wl.nwlr;
  (void)proxy, (void)m;
  if (op == 0 && *n < 256)
    list[*n] = (Toplevel){.proxy = (struct wl_proxy *)a[0].o, .ext = ext}, LISTEN(a[0].o, on_toplevel, &list[(*n)++]);
  return 0;
}

static bool usable(uint32_t f) { return f == 0 || f == 1 || f == 0x34324241 || f == 0x34324258; }

EVENT(on_sc_frame) {
  Frame *f = (Frame *)impl;
  (void)proxy, (void)m;
  if (op == 0) {
    if (!f->has_fmt && usable(a[0].u))
      f->fmt = a[0].u, f->w = a[1].u, f->h = a[2].u, f->stride = a[3].u, f->has_fmt = true;
    if (wl_proxy_get_version(proxy) < 3)
      f->offered = true;
  }
  if (op == 1)
    f->yinvert = a[0].u & 1;
  if (op == 2)
    f->done = true;
  if (op == 3)
    f->failed = true;
  if (op == 6)
    f->offered = true;
  return 0;
}

EVENT(on_session) {
  Frame *f = (Frame *)impl;
  (void)proxy, (void)m;
  if (op == 5)
    f->failed = true;
  if (f->offered || f->failed)
    return 0; // A frame keeps its initial constraints if the compositor sends a newer set.
  if (op == 0)
    f->w = a[0].u, f->h = a[1].u, f->stride = a[0].u * 4;
  if (op == 1 && !f->has_fmt && usable(a[0].u))
    f->fmt = a[0].u, f->has_fmt = true;
  if (op == 4)
    f->offered = true;
  return 0;
}

EVENT(on_cframe) {
  Frame *f = (Frame *)impl;
  (void)proxy, (void)m;
  if (op == 0)
    f->transform = a[0].u;
  if (op == 3)
    f->done = true;
  if (op == 4)
    f->failed = true;
  return 0;
}

EVENT(on_seat) { // Bits zero and one indicate pointer and keyboard capabilities.
  (void)impl, (void)proxy, (void)m;
  if (op == 0)
    wl.caps = a[0].u;
  return 0;
}

static void on_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
  static const struct {
    const struct wl_interface *iface;
    struct wl_proxy **slot;
  } want[] = {{&xdg_mgr_iface, &wl.xdg_mgr},         {&sc_mgr_iface, &wl.screencopy}, {&copy_mgr_iface, &wl.copy_mgr},
              {&out_src_iface, &wl.out_src},         {&top_src_iface, &wl.top_src},   {&ext_list_iface, &wl.ext_list},
              {&wlr_list_iface, &wl.wlr_list},       {&ext_dc_iface, &wl.ext_dc},     {&wlr_dc_iface, &wl.wlr_dc},
              {&layer_shell_iface, &wl.layer_shell}, {&shape_mgr_iface, &wl.shapes}};
  (void)data;
  if (!strcmp(iface, "wl_shm"))
    wl.shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
  else if (!strcmp(iface, "wl_compositor"))
    wl.compositor = wl_registry_bind(reg, name, &wl_compositor_interface, lo(ver, 4));
  else if (!strcmp(iface, "wl_seat") && !wl.seat) {
    wl.seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
    LISTEN(wl.seat, on_seat, NULL);
  } else if (!strcmp(iface, "wl_output") && wl.nout < 16) {
    Output *o = &wl.out[wl.nout++];
    o->wl = wl_registry_bind(reg, name, &wl_output_interface, lo(ver, 2));
    LISTEN(o->wl, on_output, o);
  } else
    for (size_t i = 0; i < sizeof want / sizeof *want; i++)
      if (!strcmp(iface, want[i].iface->name))
        *want[i].slot = wl_registry_bind(reg, name, want[i].iface, lo(ver, want[i].iface->version));
  if (!strcmp(iface, ext_list_iface.name))
    LISTEN(wl.ext_list, on_toplevel_list, wl.top);
  if (!strcmp(iface, wlr_list_iface.name))
    LISTEN(wl.wlr_list, on_toplevel_list, wl.wlr_top);
}

static void on_global_remove(void *data, struct wl_registry *reg, uint32_t name) { (void)data, (void)reg, (void)name; }

static bool wl_wait(bool *done, bool *failed) {
  struct timespec start, now;
  if (clock_gettime(CLOCK_MONOTONIC, &start))
    return false;
  while (!*done && (!failed || !*failed)) {
    while (wl_display_prepare_read(wl.dpy) != 0)
      if (wl_display_dispatch_pending(wl.dpy) < 0)
        return false;
    if (*done || (failed && *failed)) {
      wl_display_cancel_read(wl.dpy);
      break;
    }
    int flushed = wl_display_flush(wl.dpy);
    if (flushed < 0 && errno != EAGAIN) {
      wl_display_cancel_read(wl.dpy);
      return false;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &now)) {
      wl_display_cancel_read(wl.dpy);
      return false;
    }
    int64_t left = 20000 - ((int64_t)(now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000);
    if (left <= 0) {
      wl_display_cancel_read(wl.dpy);
      return false;
    }
    struct pollfd p = {wl_display_get_fd(wl.dpy), POLLIN | (flushed < 0 ? POLLOUT : 0), 0};
    int r = poll(&p, 1, (int)left);
    if (r < 0 && errno == EINTR) {
      wl_display_cancel_read(wl.dpy);
      continue;
    }
    if (r <= 0 || !(p.revents & (POLLIN | POLLOUT))) {
      wl_display_cancel_read(wl.dpy);
      return false;
    }
    if (!(p.revents & POLLIN)) {
      wl_display_cancel_read(wl.dpy);
      continue;
    }
    if (wl_display_read_events(wl.dpy) < 0 || wl_display_dispatch_pending(wl.dpy) < 0)
      return false;
  }
  return *done && (!failed || !*failed);
}

static void wl_sync_done(void *data, struct wl_callback *cb, uint32_t serial) {
  (void)serial;
  *(bool *)data = true;
  wl_callback_destroy(cb);
}

static bool wl_roundtrip(void) {
  bool done = false;
  struct wl_callback *cb = wl_display_sync(wl.dpy);
  static const struct wl_callback_listener listener = {wl_sync_done};
  if (!cb)
    return false;
  if (wl_callback_add_listener(cb, &listener, &done) < 0)
    return wl_callback_destroy(cb), false;
  bool ok = wl_wait(&done, NULL);
  if (!done)
    wl_callback_destroy(cb);
  return ok;
}

static bool wl_connect(void) {
  static int state; // Connection status is zero before the first attempt and negative after failure.
  if (state)
    return state > 0;
  state = -1;
  if (!getenv("WAYLAND_DISPLAY") || !(wl.dpy = wl_display_connect(NULL)))
    return false;
  static const struct wl_registry_listener listener = {on_global, on_global_remove};
  struct wl_registry *reg = wl_display_get_registry(wl.dpy);
  if (!reg || wl_registry_add_listener(reg, &listener, NULL) < 0 || !wl_roundtrip())
    goto failed;
  for (int i = 0; i < wl.nout && wl.xdg_mgr; i++)
    LISTEN(REQ(wl.xdg_mgr, 1, &xdg_output_iface, NULL, wl.out[i].wl), on_xdg_output, &wl.out[i]);
  if (!wl_roundtrip() || !wl_roundtrip())
    goto failed;
  state = 1;
  return true;
failed:
  wl_display_disconnect(wl.dpy);
  wl.dpy = NULL;
  return false;
}

static bool wl_init(void) { return wl_connect() && wl.shm && (wl.screencopy || (wl.copy_mgr && wl.out_src)); }

static int wl_screens(Box *out, int max) {
  int n = 0;
  for (int i = 0; i < wl.nout && n < max; i++)
    if (!empty(wl.out[i].box))
      out[n++] = wl.out[i].box;
  return n;
}

static int64_t top_id(int i) { return wl.top[i].id ? wl.top[i].id : (uint32_t)(i + 1); }

static int wl_windows(Win *out, int max) {
  int n = 0;
  for (int i = 0; i < wl.ntop && n < max; i++) {
    if (wl.top[i].closed)
      continue;
    out[n] = (Win){.id = top_id(i)};
    snprintf(out[n].title, sizeof out->title, "%s: %s", wl.top[i].app_id, wl.top[i].title);
    n++;
  }
  return n;
}

static bool same_toplevel(const Toplevel *a, const Toplevel *b) {
  return !a->closed && !b->closed && !strcmp(a->title, b->title) && !strcmp(a->app_id, b->app_id);
}

static int64_t wl_focused(void) {
  int64_t id = 0;
  for (int i = 0; i < wl.nwlr; i++) {
    if (!wl.wlr_top[i].active || wl.wlr_top[i].closed)
      continue;
    for (int j = 0; j < wl.nwlr; j++)
      if (i != j && same_toplevel(&wl.wlr_top[i], &wl.wlr_top[j]))
        return 0;
    for (int j = 0; j < wl.ntop; j++)
      if (same_toplevel(&wl.top[j], &wl.wlr_top[i])) {
        if (id)
          return 0;
        id = top_id(j);
      }
  }
  return id;
}

// Undo a wl_output transform so the image appears as it does on screen.
static void orient(Image *im, int t) {
  if (!t)
    return;
  int w = im->w, h = im->h, rot = t & 3, W = rot & 1 ? h : w, H = rot & 1 ? w : h;
  uint8_t *o = xalloc(NULL, (size_t)w * h * 3), *d = o;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++, d += 3) {
      int u = t & 4 ? W - 1 - x : x, sx = rot == 0 ? u : rot == 1 ? y : rot == 2 ? w - 1 - u : w - 1 - y;
      int sy = rot == 0 ? y : rot == 1 ? h - 1 - u : rot == 2 ? h - 1 - y : u;
      memcpy(d, im->rgb + ((size_t)sy * w + sx) * 3, 3);
    }
  free(im->rgb);
  *im = (Image){W, H, o};
}

// Give a capture frame a shared-memory buffer, wait for the copy, and convert it.
static bool wl_copy(struct wl_proxy *frame, Frame *f, bool ext, Image *out) {
  const uint32_t w = f->w, h = f->h, stride = f->stride, fmt = f->fmt;
  if (!w || !h || w > INT_MAX / 4 || h > INT_MAX || stride < w * 4 || stride > INT_MAX || h > CAPTURE_LIMIT / stride)
    return false;
  size_t size = (size_t)stride * h;
  int fd = memfd_create("pst", MFD_CLOEXEC);
  if (fd < 0)
    return false;
  uint8_t *px = ftruncate(fd, size) ? MAP_FAILED : mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (px == MAP_FAILED)
    return close(fd), false;
  struct wl_shm_pool *pool = wl_shm_create_pool(wl.shm, fd, size);
  struct wl_buffer *buf = pool ? wl_shm_pool_create_buffer(pool, 0, w, h, stride, fmt) : NULL;
  if (pool)
    wl_shm_pool_destroy(pool);
  close(fd);
  if (!buf)
    return munmap(px, size), false;
  if (ext)
    REQ(frame, 1, NULL, buf), REQ(frame, 2, NULL, 0, 0, (int32_t)w, (int32_t)h), REQ(frame, 3, NULL, NULL);
  else
    REQ(frame, 0, NULL, buf);
  bool completed = wl_wait(&f->done, &f->failed);
  bool bgr = fmt == 0 || fmt == 1;
  if (completed) {
    *out =
        f->yinvert ? take(w, h, px + (size_t)(h - 1) * stride, -(ptrdiff_t)stride, bgr) : take(w, h, px, stride, bgr);
    orient(out, f->transform);
  }
  munmap(px, size), wl_buffer_destroy(buf);
  return completed;
}

static bool wl_screencopy(Output *o, Image *out) {
  Frame f = {.transform = o->transform};
  struct wl_proxy *frame = REQ(wl.screencopy, 0, &sc_frame_iface, NULL, (int32_t)opt.cursor, o->wl);
  if (!frame)
    return false;
  bool ok = LISTEN(frame, on_sc_frame, &f) == 0 && wl_wait(&f.offered, &f.failed) && f.has_fmt &&
            wl_copy(frame, &f, false, out);
  DESTROY(frame, 1);
  return ok;
}

static bool wl_ext_copy(struct wl_proxy *source, Image *out) {
  if (!source)
    return false;
  Frame f = {0};
  struct wl_proxy *session = REQ(wl.copy_mgr, 0, &session_iface, NULL, source, (uint32_t)opt.cursor);
  if (!session)
    return DESTROY(source, 0), false;
  bool offered = LISTEN(session, on_session, &f) == 0 && wl_wait(&f.offered, &f.failed);
  bool ok = false;
  if (offered && f.has_fmt) {
    struct wl_proxy *frame = REQ(session, 0, &cframe_iface, NULL);
    if (frame) {
      ok = LISTEN(frame, on_cframe, &f) == 0 && wl_copy(frame, &f, true, out);
      DESTROY(frame, 0);
    }
  }
  DESTROY(session, 1), DESTROY(source, 0);
  return ok;
}

static bool wl_output_grab(Output *o, Image *out) {
  Image im = {0};
  if (wl.screencopy && wl_screencopy(o, &im))
    return *out = im, true;
  free(im.rgb);
  im = (Image){0};
  if (wl.copy_mgr && wl.out_src && wl_ext_copy(REQ(wl.out_src, 0, &source_iface, NULL, o->wl), &im))
    return *out = im, true;
  free(im.rgb);
  return false;
}

static bool wl_grab(Box r, int64_t win, Image *out) {
  if (win) {
    int i = 0;
    while (i < wl.ntop && (wl.top[i].closed || top_id(i) != win))
      i++;
    if (!wl.top_src || !wl.copy_mgr || i == wl.ntop)
      return die("this compositor cannot capture windows"), false;
    return wl_ext_copy(REQ(wl.top_src, 0, &source_iface, NULL, wl.top[i].proxy), out);
  }
  Image part[16];
  Box from[16];
  int n = 0;
  double scale = 0;
  for (int i = 0; i < wl.nout; i++) {
    Output *o = &wl.out[i];
    if (empty(meet(r, o->box)))
      continue;
    bool ok = wl_output_grab(o, &part[n]);
    if (!ok) { // Fail the capture when a display's pixels are missing.
      while (n--)
        free(part[n].rgb);
      return false;
    }
    from[n] = o->box, scale = fmax(scale, (double)part[n].w / o->box.w), n++;
  }
  if (!n)
    return false;
  return assemble(r, scale, n, part, from, out);
}

typedef struct {
  Output *o;
  struct wl_surface *surface;
  struct wl_proxy *layer;
  int w, h, scale; // The scale converts these logical dimensions into buffer pixels.
  void *mapping;
  size_t mapping_size;
  struct {
    struct wl_buffer *buf;
    uint32_t *px;
    bool busy;
    Boxes stale;
  } b[2]; // Stale regions have not been copied into this buffer yet.
} Panel;

static Panel panels[16];
static Panel *under;
static struct wl_proxy *shape_device;

static void wl_present(Panel *p);
EVENT(on_release) { // Present pending changes as soon as a buffer is released.
  (void)proxy, (void)op, (void)m, (void)a;
  *(bool *)impl = false;
  for (int i = 0; i < wl.nout; i++)
    wl_present(&panels[i]);
  return 0;
}

// Copy only regions changed since this buffer was last presented.
static void wl_present(Panel *p) {
  int i = p->b[0].busy ? 1 : 0, W = p->w * p->scale, H = p->h * p->scale;
  if (picker.done || W <= 0 || H <= 0 || !p->b[0].buf || !p->b[i].stale.n)
    return;
  if (p->b[i].busy)
    return; // Wait for a release when both buffers are in use.
  Box src = picker_box(p->o->box), frame = {0, 0, picker.width, picker.height};
  if (empty(src) || empty(frame))
    return;
  for (int k = 0; k < p->b[i].stale.n; k++) {
    Box d = meet(meet(p->b[i].stale.r[k], src), frame);
    if (empty(d))
      continue;
    // Compute scaled coordinates in 64 bits before clamping to the buffer.
    int y0 = (int)(((int64_t)d.y - src.y) * H / src.h);
    int y1 = (int)((((int64_t)d.y + d.h - src.y) * H + src.h - 1) / src.h);
    int x0 = (int)(((int64_t)d.x - src.x) * W / src.w);
    int x1 = (int)((((int64_t)d.x + d.w - src.x) * W + src.w - 1) / src.w);
    for (int y = y0; y < y1; y++) { // The combined frame uses the finest output scale.
      int64_t source_y = (int64_t)src.y + (int64_t)y * src.h / H;
      int sy = source_y < 0 ? 0 : source_y >= picker.height ? picker.height - 1 : (int)source_y;
      const uint32_t *row = picker.pixels + (size_t)sy * picker.width;
      uint32_t *o = p->b[i].px + (size_t)y * W;
      if (src.w == W && (int64_t)src.x + x0 >= 0 && (int64_t)src.x + x1 <= picker.width)
        memcpy(o + x0, row + src.x + x0, (size_t)(x1 - x0) * 4);
      else
        for (int x = x0; x < x1; x++) {
          int64_t sx = (int64_t)src.x + (int64_t)x * src.w / W;
          o[x] = row[sx < 0 ? 0 : sx >= picker.width ? picker.width - 1 : (int)sx];
        }
    }
    wl_surface_damage_buffer(p->surface, x0, y0, x1 - x0, y1 - y0);
  }
  wl_surface_attach(p->surface, p->b[i].buf, 0, 0);
  wl_surface_commit(p->surface);
  p->b[i].busy = true, p->b[i].stale.n = 0;
}

EVENT(on_layer) {
  Panel *p = (Panel *)impl;
  (void)proxy, (void)m;
  if (picker.done)
    return 0;
  if (op == 1)
    return picker_finish(PICK_CANCEL), 0;
  REQ(p->layer, 6, NULL, a[0].u);
  if (p->b[0].buf)
    return 0;
  int fd = -1;
  struct wl_shm_pool *pool = NULL;
  int scale = hi(1, p->o->scale);
  if (a[1].u > (uint32_t)INT_MAX / scale || a[2].u > (uint32_t)INT_MAX / scale)
    goto fail;
  size_t W = (size_t)a[1].u * scale, H = (size_t)a[2].u * scale;
  if (!W || !H || W > INT_MAX / 8 || H > (size_t)INT_MAX / (W * 8) || !image_bytes_ok(W, H, 4))
    goto fail;
  p->w = a[1].u, p->h = a[2].u, p->scale = hi(1, p->o->scale);
  size_t size = W * H * 4;
  fd = memfd_create("pst-picker", MFD_CLOEXEC);
  if (fd < 0 || ftruncate(fd, 2 * size) < 0)
    goto fail;
  void *px = mmap(NULL, 2 * size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (px == MAP_FAILED)
    goto fail;
  p->mapping = px, p->mapping_size = 2 * size;
  pool = wl_shm_create_pool(wl.shm, fd, 2 * size);
  if (!pool)
    goto fail;
  for (int i = 0; i < 2; i++) {
    p->b[i].buf = wl_shm_pool_create_buffer(pool, i * size, W, H, W * 4, WL_SHM_FORMAT_XRGB8888);
    if (!p->b[i].buf || LISTEN(p->b[i].buf, on_release, &p->b[i].busy) < 0)
      goto fail;
    p->b[i].px = (uint32_t *)((uint8_t *)px + i * size);
  }
  wl_shm_pool_destroy(pool), close(fd);
  wl_surface_set_buffer_scale(p->surface, p->scale);
  Box all = meet(picker_box(p->o->box), (Box){0, 0, picker.width, picker.height});
  p->b[0].stale = p->b[1].stale = (Boxes){{all}, 1};
  wl_present(p);
  return 0;
fail:
  if (pool)
    wl_shm_pool_destroy(pool);
  if (fd >= 0)
    close(fd);
  picker_finish(-1);
  die("cannot allocate picker buffers");
  return 0;
}

static void pointer_at(wl_fixed_t x, wl_fixed_t y) {
  if (under)
    picker_move((under->o->box.x + wl_fixed_to_double(x) - picker.view.x) * picker.scale,
                (under->o->box.y + wl_fixed_to_double(y) - picker.view.y) * picker.scale);
}

EVENT(on_pointer) {
  (void)impl, (void)proxy, (void)m;
  if (op == 0) {
    for (int i = 0; i < wl.nout; i++)
      if ((void *)panels[i].surface == (void *)a[1].o)
        under = &panels[i];
    if (shape_device)
      REQ(shape_device, 1, NULL, a[0].u, 8u);
    pointer_at(a[2].f, a[3].f);
  }
  if (op == 2)
    pointer_at(a[1].f, a[2].f);
  if (op == 3 && a[2].u == 0x110)
    a[3].u ? picker_press() : picker_release();
  if (op == 3 && a[2].u == 0x111 && a[3].u)
    picker_key(K_ESC);
  return 0;
}

EVENT(on_keyboard) {
  (void)impl, (void)proxy, (void)m;
  if (op == 0)
    close(a[1].h); // The picker uses evdev scancodes independently of the keyboard layout.
  if (op == 3 && a[3].u == 1) {
    uint32_t k = a[2].u;
    picker_key(k == 1               ? K_ESC
               : k == 28 || k == 96 ? K_ENTER
               : k == 57            ? K_SPACE
               : k == 105           ? K_LEFT
               : k == 106           ? K_RIGHT
               : k == 103           ? K_UP
               : k == 108           ? K_DOWN
                                    : 0);
  }
  return 0;
}

static int picker_dispatch(void) {
  int wait = picker_motion_ms();
  if (!stop_picker && wait < 0)
    return wl_display_dispatch(wl.dpy);
  if (stop_picker && stop_picker()) {
    picker_finish(PICK_CANCEL);
    return 0;
  }
  int pending = wl_display_dispatch_pending(wl.dpy);
  if (pending)
    return pending;
  int flushed = wl_display_flush(wl.dpy);
  if (flushed < 0 && errno != EAGAIN)
    return -1;
  struct pollfd p = {wl_display_get_fd(wl.dpy), POLLIN | (flushed < 0 ? POLLOUT : 0), 0};
  int ready = poll(&p, 1, wait < 0 ? 80 : wait);
  if (ready < 0)
    return errno == EINTR ? 0 : -1;
  if (p.revents & (POLLERR | POLLHUP | POLLNVAL))
    return -1;
  return p.revents & POLLIN ? wl_display_dispatch(wl.dpy) : 0;
}

static bool wl_overlay(void) {
  if (!wl.layer_shell || !wl.compositor || !wl.seat)
    return die("this compositor has no wlr-layer-shell for the picker"), false;
  if (!wl_roundtrip())
    return false;
  if (!(wl.caps & 1))
    return die("no pointer to pick with"), false;
#ifdef __linux__
  picker_linux_style();
#endif
  struct wl_pointer *pointer = wl_seat_get_pointer(wl.seat);
  struct wl_keyboard *keyboard = wl.caps & 2 ? wl_seat_get_keyboard(wl.seat) : NULL;
  if (!pointer || ((wl.caps & 2) && !keyboard) || LISTEN(pointer, on_pointer, NULL) < 0 ||
      (keyboard && LISTEN(keyboard, on_keyboard, NULL) < 0)) {
    picker_finish(-1);
    goto done;
  }
  if (wl.shapes)
    shape_device = REQ(wl.shapes, 1, &shape_device_iface, NULL, pointer);
  for (int i = 0; i < wl.nout; i++) {
    Panel *p = &panels[i];
    *p = (Panel){.o = &wl.out[i], .surface = wl_compositor_create_surface(wl.compositor)};
    if (!p->surface) {
      picker_finish(-1);
      break;
    }
    p->layer = REQ(wl.layer_shell, 0, &layer_surface_iface, NULL, p->surface, wl.out[i].wl, 3u, "pst-picker");
    if (!p->layer || LISTEN(p->layer, on_layer, p) < 0) {
      picker_finish(-1);
      break;
    }
    REQ(p->layer, 1, NULL, 15u), REQ(p->layer, 2, NULL, -1), REQ(p->layer, 4, NULL, 1u);
    wl_surface_commit(p->surface);
  }
  picker_draw(), picker.damage.n = 0; // The initial surface configuration copies the full frame.
  while (!picker.done && picker_dispatch() >= 0) {
    picker_tick();
    if (picker.dirty && !picker.done) {
      picker_draw();
      for (int i = 0; i < wl.nout; i++)
        for (int k = 0; k < 2; k++)
          for (int j = 0; j < picker.damage.n; j++)
            add_box(&panels[i].b[k].stale, picker.damage.r[j]);
      picker.damage.n = 0;
      for (int i = 0; i < wl.nout; i++)
        wl_present(&panels[i]);
    }
  }
done:
  for (int i = 0; i < wl.nout; i++) {
    for (int k = 0; k < 2; k++)
      if (panels[i].b[k].buf)
        wl_buffer_destroy(panels[i].b[k].buf);
    if (panels[i].mapping)
      munmap(panels[i].mapping, panels[i].mapping_size);
    if (panels[i].layer)
      DESTROY(panels[i].layer, 7);
    if (panels[i].surface)
      wl_surface_destroy(panels[i].surface);
    panels[i] = (Panel){0};
  }
  if (shape_device)
    DESTROY(shape_device, 0), shape_device = NULL;
  if (pointer)
    wl_pointer_destroy(pointer);
  if (keyboard)
    wl_keyboard_destroy(keyboard);
  bool removed = wl_roundtrip(); // Wait for overlay removal before allowing another capture.
  return removed && picker.done && picker.result >= 0;
}

static void wl_info(void) {
  static const struct {
    const char *name;
    struct wl_proxy **have;
  } protocols[] = {{"ext-image-copy-capture", &wl.copy_mgr},
                   {"wlr-screencopy", &wl.screencopy},
                   {"ext-foreign-toplevel-list", &wl.ext_list},
                   {"wlr-foreign-toplevel", &wl.wlr_list},
                   {"wlr-layer-shell", &wl.layer_shell},
                   {"cursor-shape", &wl.shapes},
                   {"ext-data-control", &wl.ext_dc},
                   {"wlr-data-control", &wl.wlr_dc},
                   {"xdg-output", &wl.xdg_mgr}};
  printf("protocols");
  for (size_t i = 0; i < sizeof protocols / sizeof *protocols; i++)
    printf(" %s%s", *protocols[i].have ? "+" : "-", protocols[i].name);
  printf("\n%s%s\n", lab("windows"),
         wl.top_src && wl.copy_mgr ? "captured alone, even when covered"
                                   : "cannot be captured (no ext toplevel capture)");
  for (int i = 0; i < wl.nout; i++) {
    Output *o = &wl.out[i];
    printf("%s%s (%s %s): %dx%d%+d%+d logical, %dx%d px @%dx, %.3g Hz%s\n", lab("display"), o->name[0] ? o->name : "?",
           o->make, o->model, o->box.w, o->box.h, o->box.x, o->box.y, o->pw, o->ph, hi(1, o->scale), o->mhz / 1000.0,
           o->transform ? ", rotated" : "");
  }
}

static const Backend wayland = {.name = "Wayland",
                                .init = wl_init,
                                .screens = wl_screens,
                                .windows = wl_windows,
                                .focused = wl_focused,
                                .grab = wl_grab,
                                .overlay = wl_overlay,
                                .info = wl_info};
#endif // HAVE_WAYLAND

#if defined(HAVE_DBUS) && defined(HAVE_ZLIB)
#include <dbus/dbus.h>

static bool portal_init(void) {
  DBusConnection *bus = getenv("WAYLAND_DISPLAY") ? dbus_bus_get(DBUS_BUS_SESSION, NULL) : NULL;
  if (bus)
    dbus_bus_start_service_by_name(bus, "org.freedesktop.portal.Desktop", 0, NULL, NULL);
  bool ok = bus && dbus_bus_name_has_owner(bus, "org.freedesktop.portal.Desktop", NULL);
  if (bus)
    dbus_connection_unref(bus);
  return ok;
}

static int portal_screens(Box *out, int max) { return (void)out, (void)max, 0; }
static int portal_windows(Win *out, int max) { return (void)out, (void)max, 0; }
static int64_t portal_focused(void) { return -1; }

static void dict_add(DBusMessageIter *dict, const char *key, int type, const void *value) {
  DBusMessageIter entry, var;
  dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
  dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
  dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, (char[]){type, 0}, &var);
  dbus_message_iter_append_basic(&var, type, value);
  dbus_message_iter_close_container(&entry, &var), dbus_message_iter_close_container(dict, &entry);
}

static char *portal_owner(DBusConnection *bus) {
  DBusMessage *call =
      dbus_message_new_method_call(DBUS_SERVICE_DBUS, DBUS_PATH_DBUS, DBUS_INTERFACE_DBUS, "GetNameOwner");
  const char *name = "org.freedesktop.portal.Desktop", *owner = NULL;
  if (!call)
    return NULL;
  dbus_message_append_args(call, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
  DBusMessage *reply = dbus_connection_send_with_reply_and_block(bus, call, 15000, NULL);
  dbus_message_unref(call);
  char *copy = NULL;
  if (reply && dbus_message_has_sender(reply, DBUS_SERVICE_DBUS) &&
      dbus_message_get_args(reply, NULL, DBUS_TYPE_STRING, &owner, DBUS_TYPE_INVALID) && owner[0] == ':')
    copy = strcpy(xalloc(NULL, strlen(owner) + 1), owner);
  if (reply)
    dbus_message_unref(reply);
  return copy;
}

static bool portal_response(DBusMessage *msg, const char *owner, const char *handle) {
  return dbus_message_is_signal(msg, "org.freedesktop.portal.Request", "Response") &&
         dbus_message_has_sender(msg, owner) && dbus_message_has_path(msg, handle) &&
         dbus_message_has_signature(msg, "ua{sv}");
}

static DBusMessage *portal_call(const char *method, bool interactive) {
  static const char match[] = "type='signal',sender='org.freedesktop.portal.Desktop',"
                              "interface='org.freedesktop.portal.Request',member='Response'";
  DBusConnection *bus = dbus_bus_get(DBUS_BUS_SESSION, NULL);
  if (!bus)
    return NULL;
  char *owner = portal_owner(bus);
  DBusMessage *call = NULL, *reply = NULL, *response = NULL;
  bool matched = false;
  if (!owner)
    goto done;
  dbus_bus_add_match(bus, match, NULL);
  matched = true;
  call = dbus_message_new_method_call(owner, "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Screenshot",
                                      method);
  if (!call)
    goto done;
  DBusMessageIter it, dict;
  const char *parent = "", *token = "pst";
  dbus_bool_t ask = interactive;
  dbus_message_iter_init_append(call, &it);
  dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &parent);
  dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
  dict_add(&dict, "handle_token", DBUS_TYPE_STRING, &token);
  if (!strcmp(method, "Screenshot"))
    dict_add(&dict, "interactive", DBUS_TYPE_BOOLEAN, &ask);
  dbus_message_iter_close_container(&it, &dict);
  reply = dbus_connection_send_with_reply_and_block(bus, call, 15000, NULL);
  const char *handle = NULL;
  if (!reply || !dbus_message_has_sender(reply, owner) ||
      !dbus_message_get_args(reply, NULL, DBUS_TYPE_OBJECT_PATH, &handle, DBUS_TYPE_INVALID))
    goto done;
  struct timespec start, now;
  if (!interactive && clock_gettime(CLOCK_MONOTONIC, &start))
    goto done;
  for (;;) {
    for (DBusMessage *msg; !response && (msg = dbus_connection_pop_message(bus));)
      if (portal_response(msg, owner, handle))
        response = msg;
      else
        dbus_message_unref(msg);
    if (response)
      break;
    int remaining = -1;
    if (!interactive) {
      if (clock_gettime(CLOCK_MONOTONIC, &now))
        break;
      int64_t elapsed = (int64_t)(now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000;
      if (elapsed >= 15000)
        break;
      remaining = (int)(15000 - elapsed);
    }
    if (!dbus_connection_read_write(bus, remaining))
      break;
  }
  if (response) {
    DBusMessageIter r;
    uint32_t code;
    dbus_message_iter_init(response, &r);
    dbus_message_iter_get_basic(&r, &code);
    if (code) {
      note("portal: request %s", code == 1 ? "cancelled" : "failed");
      dbus_message_unref(response), response = NULL;
    }
  }
done:
  if (call)
    dbus_message_unref(call);
  if (reply)
    dbus_message_unref(reply);
  if (matched)
    dbus_bus_remove_match(bus, match, NULL);
  free(owner);
  dbus_connection_unref(bus);
  return response;
}

// Find `key` in a Response's results and position `var` inside its variant.
static bool portal_result(DBusMessage *response, const char *key, DBusMessageIter *var) {
  DBusMessageIter r, results, entry;
  if (!dbus_message_has_signature(response, "ua{sv}"))
    return false;
  dbus_message_iter_init(response, &r), dbus_message_iter_next(&r), dbus_message_iter_recurse(&r, &results);
  for (; dbus_message_iter_get_arg_type(&results) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&results)) {
    const char *k;
    dbus_message_iter_recurse(&results, &entry), dbus_message_iter_get_basic(&entry, &k);
    dbus_message_iter_next(&entry), dbus_message_iter_recurse(&entry, var);
    if (!strcmp(k, key))
      return true;
  }
  return false;
}

static char *portal_path(const char *uri) {
  if (strncmp(uri, "file:///", 8))
    return NULL;
  char *path = xalloc(NULL, strlen(uri) - 6), *o = path;
  for (const char *p = uri + 7; *p; p++) {
    if (*p == '?' || *p == '#')
      return free(path), NULL;
    if (*p != '%') {
      *o++ = *p;
      continue;
    }
    if (!p[1] || !p[2] || !isxdigit((unsigned char)p[1]) || !isxdigit((unsigned char)p[2]))
      return free(path), NULL;
    int c = (int)strtol((char[]){p[1], p[2], 0}, NULL, 16);
    if (!c)
      return free(path), NULL;
    *o++ = (char)c;
    p += 2;
  }
  *o = 0;
  return path;
}

static char *portal_shot(bool interactive) {
  DBusMessage *response = portal_call("Screenshot", interactive);
  DBusMessageIter var;
  const char *uri;
  char *path = NULL;
  if (response && portal_result(response, "uri", &var) && dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING) {
    dbus_message_iter_get_basic(&var, &uri);
    path = portal_path(uri);
  }
  if (response)
    dbus_message_unref(response);
  return path;
}

static bool portal_rgb(DBusMessageIter *var, uint8_t rgb[3]) {
  char *signature = dbus_message_iter_get_signature(var);
  bool ok = signature && !strcmp(signature, "(ddd)");
  dbus_free(signature);
  if (!ok)
    return false;
  DBusMessageIter color;
  dbus_message_iter_recurse(var, &color);
  uint8_t result[3];
  for (int i = 0; i < 3; i++, dbus_message_iter_next(&color)) {
    double v;
    dbus_message_iter_get_basic(&color, &v);
    if (!isfinite(v) || v < 0 || v > 1)
      return false;
    result[i] = (uint8_t)lround(v * 255);
  }
  memcpy(rgb, result, 3);
  return true;
}

static bool portal_color(uint8_t rgb[3]) {
  DBusMessage *response = portal_call("PickColor", true);
  DBusMessageIter var;
  bool ok = response && portal_result(response, "color", &var) && portal_rgb(&var, rgb);
  if (response)
    dbus_message_unref(response);
  return ok;
}

// Portal PNG decoding supports noninterlaced 8-bit RGB and RGBA.
static bool png_load(const char *path, Image *im) {
  int fd = open(path, O_RDONLY | O_NONBLOCK);
  if (fd < 0)
    return false;
  struct stat st;
  if (fstat(fd, &st) || !S_ISREG(st.st_mode))
    return close(fd), false;
  FILE *f = fdopen(fd, "rb");
  Buf file = {0}, idat = {0};
  if (!f)
    return close(fd), false;
  bool ok = true;
  for (size_t k; file.n <= CAPTURE_LIMIT - (1u << 16) && (k = fread(reserve(&file, 1 << 16), 1, 1 << 16, f)) > 0;)
    file.n += k;
  if (ferror(f) || file.n > CAPTURE_LIMIT - (1u << 16) || !feof(f))
    ok = false;
  if (fclose(f))
    ok = false;
  const uint8_t *p = file.p;
  uint32_t w = 0, h = 0;
  uint8_t depth = 0, color = 0, lace = 1;
  bool ihdr = false, end = false, header_ok = false;
  size_t at = 8;
  if (ok && (file.n < 8 || memcmp(p, "\x89PNG\r\n\x1a\n", 8)))
    ok = false;
  while (ok && file.n - at >= 12) {
    uint32_t n = (uint32_t)p[at] << 24 | (uint32_t)p[at + 1] << 16 | (uint32_t)p[at + 2] << 8 | p[at + 3];
    const uint8_t *type = p + at + 4, *d = type + 4;
    if (n > file.n - at - 12 || crc32_of(type, (size_t)n + 4) != ((uint32_t)d[n] << 24 | (uint32_t)d[n + 1] << 16 |
                                                                  (uint32_t)d[n + 2] << 8 | d[n + 3])) {
      ok = false;
      break;
    }
    if (!memcmp(type, "IHDR", 4)) {
      if (ihdr || at != 8 || n != 13) {
        ok = false;
        break;
      }
      ihdr = true;
      w = (uint32_t)d[0] << 24 | (uint32_t)d[1] << 16 | (uint32_t)d[2] << 8 | d[3];
      h = (uint32_t)d[4] << 24 | (uint32_t)d[5] << 16 | (uint32_t)d[6] << 8 | d[7];
      depth = d[8], color = d[9], lace = d[12], header_ok = !d[10] && !d[11];
    } else if (!ihdr) {
      ok = false;
      break;
    } else if (!memcmp(type, "IDAT", 4)) {
      if (idat.n > CAPTURE_LIMIT - n) {
        ok = false;
        break;
      }
      put(&idat, d, n);
    } else if (!memcmp(type, "IEND", 4)) {
      end = n == 0 && idat.n > 0;
      at += 12;
      break;
    } else if (!(type[0] & 0x20)) {
      ok = false; // An unknown critical PNG chunk prevents decoding.
      break;
    }
    at += 12 + (size_t)n;
  }
  int bpp = color == 6 ? 4 : 3;
  size_t row = (size_t)w * bpp;
  ok = ok && end && at == file.n && w && h && w <= 1 << 15 && h <= 1 << 15 && depth == 8 &&
       (color == 2 || color == 6) && !lace && header_ok;
  uLongf n = ok ? (row + 1) * h : 0;
  ok = ok && n <= CAPTURE_LIMIT && image_bytes_ok(w, h, 3);
  uint8_t *raw = ok ? xalloc(NULL, n) : NULL;
  ok = ok && uncompress(raw, &n, idat.p, idat.n) == Z_OK && n == (row + 1) * h;
  for (uint32_t y = 0; ok && y < h; y++) {
    uint8_t *cur = raw + y * (row + 1) + 1, *up = y ? cur - row - 1 : NULL, f = cur[-1];
    ok = f <= 4;
    for (size_t i = 0; ok && i < row; i++) {
      int a = i >= (size_t)bpp ? cur[i - bpp] : 0, b = up ? up[i] : 0, c = up && i >= (size_t)bpp ? up[i - bpp] : 0;
      cur[i] += f == 1 ? a : f == 2 ? b : f == 3 ? (a + b) / 2 : f == 4 ? paeth(a, b, c) : 0;
    }
  }
  if (ok) {
    *im = (Image){w, h, xalloc(NULL, (size_t)w * h * 3)};
    for (uint32_t y = 0; y < h; y++)
      for (uint32_t x = 0; x < w; x++)
        memcpy(im->rgb + ((size_t)y * w + x) * 3, raw + y * (row + 1) + 1 + (size_t)x * bpp, 3);
  }
  free(raw), free(file.p), free(idat.p);
  return ok;
}

static bool portal_grab(Box r, int64_t win, Image *out) {
  char *path = portal_shot(win == -1);
  Image full;
  bool ok = path && png_load(path, &full);
  if (path)
    free(path); // The portal retains ownership of the supplied screenshot.
  if (!ok)
    return false;
  Box b = win ? (Box){0, 0, full.w, full.h} : meet(r, (Box){0, 0, full.w, full.h});
  if (empty(b))
    return free(full.rgb), false;
  if (same(b, (Box){0, 0, full.w, full.h}))
    return *out = full, true;
  *out = crop(full, b);
  free(full.rgb);
  return true;
}

static int portal_pick(bool color, Image *out, uint8_t rgb[3]) {
  if (color)
    return portal_color(rgb) ? PICK_COLOR : PICK_CANCEL;
  return portal_grab((Box){0}, -1, out) ? PICK_REGION : PICK_CANCEL;
}

static void portal_info(void) {
  printf("%sorg.freedesktop.portal.Screenshot (screens; '.', '@' and -p use the desktop's own dialog)\n",
         lab("portal"));
}

static const Backend portal = {.name = "xdg-desktop-portal",
                               .init = portal_init,
                               .screens = portal_screens,
                               .windows = portal_windows,
                               .focused = portal_focused,
                               .grab = portal_grab,
                               .native_pick = portal_pick,
                               .info = portal_info};
#endif // HAVE_DBUS && HAVE_ZLIB

#ifdef HAVE_X11
#include <X11/XKBlib.h>
#include "../common/x11_clipboard.h"
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>

static Display *dpy;
static Window root;

static int x11_ignore(Display *d, XErrorEvent *e) {
  return (void)d, (void)e, 0;
} // Windows may disappear between X11 requests.

static bool x11_init(void) {
  if (!(dpy = XOpenDisplay(NULL)))
    return false;
  XSetErrorHandler(x11_ignore);
  root = DefaultRootWindow(dpy);
  return true;
}

static int x11_screens(Box *out, int max) {
  int n = 0;
  XRRMonitorInfo *m = XRRGetMonitors(dpy, root, True, &n);
  for (int i = 0; i < n && i < max; i++)
    out[i] = (Box){m[i].x, m[i].y, m[i].width, m[i].height};
  if (m)
    XRRFreeMonitors(m);
  if (n < 1)
    out[0] = (Box){0, 0, DisplayWidth(dpy, DefaultScreen(dpy)), DisplayHeight(dpy, DefaultScreen(dpy))};
  return n < 1 ? 1 : lo(n, max);
}

static void *prop(Window w, const char *name, Atom type, unsigned long *n) {
  Atom t;
  int f;
  unsigned long rest;
  unsigned char *p = NULL;
  *n = 0;
  int format = type == XA_WINDOW || type == XA_CARDINAL ? 32 : 8;
  if (XGetWindowProperty(dpy, w, XInternAtom(dpy, name, False), 0, 1 << 16, False, type, &t, &f, n, &rest, &p) !=
          Success ||
      t != type || f != format) {
    if (p)
      XFree(p);
    *n = 0;
    return NULL;
  }
  return p;
}

static void x11_extents(Window win, const char *prop_name, int direction, Box *r) {
  unsigned long len;
  unsigned long *e = prop(win, prop_name, XA_CARDINAL, &len);
  if (e && len == 4 && e[0] <= UINT16_MAX && e[1] <= UINT16_MAX && e[2] <= UINT16_MAX && e[3] <= UINT16_MAX) {
    Box b = {r->x - direction * (int)e[0], r->y - direction * (int)e[2], r->w + direction * (int)(e[0] + e[1]),
             r->h + direction * (int)(e[2] + e[3])};
    if (!empty(b))
      *r = b;
  }
  if (e)
    XFree(e);
}

static int x11_windows(Win *out, int max) {
  unsigned long n, len;
  Window *list = prop(root, "_NET_CLIENT_LIST_STACKING", XA_WINDOW, &n),
         child; // X11's stacking list is ordered from bottom to top.
  if (!list)
    list = prop(root, "_NET_CLIENT_LIST", XA_WINDOW, &n);
  int k = 0;
  for (unsigned long i = n; i-- && k < max;) {
    XWindowAttributes a;
    if (!XGetWindowAttributes(dpy, list[i], &a) || a.map_state != IsViewable)
      continue;
    Box r = {.w = a.width, .h = a.height};
    if (!XTranslateCoordinates(dpy, list[i], root, 0, 0, &r.x, &r.y, &child))
      continue;
    x11_extents(list[i], "_NET_FRAME_EXTENTS", 1, &r);
    x11_extents(list[i], "_GTK_FRAME_EXTENTS", -1, &r);
    Win *w = &out[k++];
    w->id = list[i], w->r = r;
    char *s = prop(list[i], "_NET_WM_NAME", XInternAtom(dpy, "UTF8_STRING", False), &len);
    XClassHint hint = {0};
    if (!s)
      XFetchName(dpy, list[i], &s);
    XGetClassHint(dpy, list[i], &hint);
    snprintf(w->title, sizeof w->title, "%s: %s", hint.res_class ? hint.res_class : "", s ? s : "");
    if (s)
      XFree(s);
    if (hint.res_name)
      XFree(hint.res_name);
    if (hint.res_class)
      XFree(hint.res_class);
  }
  if (list)
    XFree(list);
  return k;
}

static int64_t x11_focused(void) {
  unsigned long n;
  Window *w = prop(root, "_NET_ACTIVE_WINDOW", XA_WINDOW, &n);
  int64_t id = w && n ? *w : 0;
  if (w)
    XFree(w);
  return id;
}

static uint8_t channel(unsigned long px, unsigned long mask) {
  unsigned long low = mask & -mask;
  return mask ? (px & mask) / low * 255 / (mask / low) : 0;
}

static bool x11_grab(Box r, int64_t win, Image *out) {
  (void)win; // X11 captures decorated windows from the visible screen.
  r = meet(r, (Box){0, 0, DisplayWidth(dpy, DefaultScreen(dpy)), DisplayHeight(dpy, DefaultScreen(dpy))});
  if (empty(r) || r.x > INT16_MAX || r.y > INT16_MAX || r.w > UINT16_MAX || r.h > UINT16_MAX ||
      !image_bytes_ok(r.w, r.h, 4))
    return false;
  XImage *x = XGetImage(dpy, root, r.x, r.y, r.w, r.h, AllPlanes, ZPixmap);
  if (!x)
    return false;
  if (x->bits_per_pixel == 32 && x->red_mask == 0xff0000 && x->green_mask == 0xff00 && x->blue_mask == 0xff &&
      x->byte_order == LSBFirst)
    *out = take(r.w, r.h, (uint8_t *)x->data, x->bytes_per_line, true);
  else {
    *out = (Image){r.w, r.h, xalloc(NULL, (size_t)r.w * r.h * 3)};
    for (int y = 0, i = 0; y < r.h; y++)
      for (int c = 0; c < r.w; c++, i += 3) {
        unsigned long px = XGetPixel(x, c, y);
        out->rgb[i] = channel(px, x->red_mask), out->rgb[i + 1] = channel(px, x->green_mask),
        out->rgb[i + 2] = channel(px, x->blue_mask);
      }
  }
  XDestroyImage(x);
  XFixesCursorImage *cur = opt.cursor ? XFixesGetCursorImage(dpy) : NULL;
  for (int y = 0; cur && y < cur->height; y++) // Cursor pixels use premultiplied ARGB.
    for (int c = 0; c < cur->width; c++) {
      int px = cur->x - cur->xhot + c - r.x, py = cur->y - cur->yhot + y - r.y;
      if (px < 0 || py < 0 || px >= r.w || py >= r.h)
        continue;
      unsigned long argb = cur->pixels[y * cur->width + c], alpha = argb >> 24;
      uint8_t *d = out->rgb + ((size_t)py * r.w + px) * 3;
      for (int k = 0; k < 3; k++)
        d[k] = (argb >> (16 - 8 * k) & 255) + d[k] * (255 - alpha) / 255;
    }
  if (cur)
    XFree(cur);
  return true;
}

static double x11_configured_dpi(void) {
  const char *resources = XResourceManagerString(dpy);
  if (!resources)
    return 0;
  XrmInitialize();
  XrmDatabase db = XrmGetStringDatabase(resources);
  if (!db)
    return 0;
  char *type;
  XrmValue value;
  double dpi = 0;
  if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &value) && value.addr && !strcmp(type, "String")) {
    char *end;
    double number = strtod(value.addr, &end);
    while (isspace((unsigned char)*end))
      end++;
    if (!*end && number >= 48 && number <= 768)
      dpi = number;
  }
  XrmDestroyDatabase(db);
  return dpi;
}

static double x11_physical_dpi(int width, int height, int mm_width, int mm_height) {
  if (mm_width <= 0 || mm_height <= 0)
    return 96;
  double dpi = hypot(width, height) * 25.4 / hypot(mm_width, mm_height);
  return dpi >= 72 && dpi <= 384 ? dpi : 96;
}

static void x11_picker_scales(int scr) {
  double configured = x11_configured_dpi();
  int n = 0;
  XRRMonitorInfo *monitors = XRRGetMonitors(dpy, root, True, &n);
  for (int i = 0; monitors && i < n; i++) {
    const XRRMonitorInfo *m = &monitors[i];
    double dpi = configured ? configured : x11_physical_dpi(m->width, m->height, m->mwidth, m->mheight);
    picker_set_screen_scale((Box){m->x, m->y, m->width, m->height}, dpi / 96);
  }
  if (!monitors || n < 1) {
    int w = DisplayWidth(dpy, scr), h = DisplayHeight(dpy, scr);
    double dpi = configured ? configured : x11_physical_dpi(w, h, DisplayWidthMM(dpy, scr), DisplayHeightMM(dpy, scr));
    picker_set_screen_scale((Box){0, 0, w, h}, dpi / 96);
  }
  if (monitors)
    XRRFreeMonitors(monitors);
}

static bool x11_overlay(void) {
  int W = picker.width, H = picker.height, scr = DefaultScreen(dpy);
  Visual *vis = DefaultVisual(dpy, scr);
  if (DefaultDepth(dpy, scr) != 24 || vis->red_mask != 0xff0000 || vis->green_mask != 0xff00 || vis->blue_mask != 0xff)
    return die("the picker needs a 24-bit RGB display"), false;
#ifdef __linux__
  picker_linux_style();
#endif
  x11_picker_scales(scr);
  XSetWindowAttributes a = {.override_redirect = True,
                            .event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask |
                                          ButtonReleaseMask | PointerMotionMask};
  Window w = XCreateWindow(dpy, root, picker.view.x, picker.view.y, W, H, 0, CopyFromParent, InputOutput,
                           CopyFromParent, CWOverrideRedirect | CWEventMask, &a);
  if (!w)
    return false;
  Cursor cross = XCreateFontCursor(dpy, XC_crosshair);
  XImage *img = XCreateImage(dpy, vis, 24, ZPixmap, 0, (char *)picker.pixels, W, H, 32, W * 4);
  GC gc = XCreateGC(dpy, w, 0, NULL);
  if (!img || !cross || !gc) {
    if (img)
      img->data = NULL, XDestroyImage(img);
    if (gc)
      XFreeGC(dpy, gc);
    if (cross)
      XFreeCursor(dpy, cross);
    XDestroyWindow(dpy, w);
    return false;
  }
  img->byte_order = *(uint8_t *)&(uint16_t){1} ? LSBFirst : MSBFirst; // The image buffer uses the host byte order.
  XMapRaised(dpy, w);
  XSync(dpy, False);
  bool grabbed = false;
  for (int i = 0; i < 100 && !grabbed; i++) { // Retry while the window manager releases its input grabs.
    bool pointer = XGrabPointer(dpy, w, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
                                GrabModeAsync, None, cross, CurrentTime) == GrabSuccess;
    grabbed = pointer && XGrabKeyboard(dpy, w, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
    if (!grabbed) {
      if (pointer)
        XUngrabPointer(dpy, CurrentTime);
      nap(0.01);
    }
  }
  Window rw, cw;
  int rx, ry, wx, wy;
  unsigned mask;
  XQueryPointer(dpy, root, &rw, &cw, &rx, &ry, &wx, &wy, &mask);
  picker_move(rx - picker.view.x, ry - picker.view.y);
  Bool detectable = False;
  XkbSetDetectableAutoRepeat(dpy, True, &detectable);
  bool held[256] = {0};
  unsigned events = 0;
  while (grabbed && !picker.done) {
    if (stop_picker && stop_picker()) {
      picker_finish(PICK_CANCEL);
      break;
    }
    int wait = picker_motion_ms();
    XEvent e = {0};
    if ((stop_picker || wait >= 0) && !XPending(dpy)) {
      struct pollfd p = {ConnectionNumber(dpy), POLLIN, 0};
      int ready = poll(&p, 1, wait < 0 ? 80 : wait);
      if (ready > 0 && (p.revents & POLLIN) && XPending(dpy))
        XNextEvent(dpy, &e);
      else if ((ready < 0 && errno != EINTR) || (p.revents & (POLLERR | POLLHUP | POLLNVAL))) {
        picker_finish(-1);
        break;
      }
    } else
      XNextEvent(dpy, &e);
    picker_tick();
    if (e.type == MotionNotify)
      picker_move(e.xmotion.x_root - picker.view.x, e.xmotion.y_root - picker.view.y);
    if (e.type == ButtonPress && e.xbutton.button == Button1)
      picker_move(e.xbutton.x_root - picker.view.x, e.xbutton.y_root - picker.view.y), picker_press();
    if (e.type == ButtonPress && e.xbutton.button == Button3)
      picker_key(K_ESC);
    if (e.type == ButtonRelease && e.xbutton.button == Button1)
      picker_move(e.xbutton.x_root - picker.view.x, e.xbutton.y_root - picker.view.y), picker_release();
    if (e.type == KeyRelease) {
      bool repeat = false;
      if (!detectable && XPending(dpy)) {
        XEvent next;
        XPeekEvent(dpy, &next);
        repeat = next.type == KeyPress && next.xkey.keycode == e.xkey.keycode && next.xkey.time == e.xkey.time;
      }
      if (!repeat)
        held[e.xkey.keycode] = false;
    }
    if (e.type == KeyPress) {
      bool repeat = held[e.xkey.keycode];
      held[e.xkey.keycode] = true;
      KeySym k = XLookupKeysym(&e.xkey, 0);
      int key = k == XK_Escape                       ? K_ESC
                : k == XK_Return || k == XK_KP_Enter ? K_ENTER
                : k == XK_space                      ? K_SPACE
                : k == XK_Left                       ? K_LEFT
                : k == XK_Right                      ? K_RIGHT
                : k == XK_Up                         ? K_UP
                : k == XK_Down                       ? K_DOWN
                                                     : 0;
      if (!repeat || key >= K_LEFT)
        picker_key(key);
    }
    if (e.type == Expose)
      picker_damage((Box){e.xexpose.x, e.xexpose.y, e.xexpose.width, e.xexpose.height});
    if (events < PICKER_EVENT_BATCH)
      events++;
    if ((picker.dirty || picker.damage.n) && !picker.done && (events == PICKER_EVENT_BATCH || !XPending(dpy))) {
      events = 0;
      if (picker.dirty)
        picker_draw();
      for (int i = 0; i < picker.damage.n; i++) {
        Box d = picker.damage.r[i];
        XPutImage(dpy, w, gc, img, d.x, d.y, d.x, d.y, d.w, d.h);
      }
      picker.damage.n = 0;
      XFlush(dpy);
    }
  }
  img->data = NULL; // The picker retains ownership of the pixel buffer.
  XDestroyImage(img);
  XUngrabKeyboard(dpy, CurrentTime), XUngrabPointer(dpy, CurrentTime);
  XDestroyWindow(dpy, w), XFreeCursor(dpy, cross), XFreeGC(dpy, gc), XSync(dpy, False);
  return grabbed || (die("cannot grab the pointer and keyboard"), false);
}

static void x11_info(void) {
  int scr = DefaultScreen(dpy), n = 0;
  unsigned long len;
  Window *check = prop(root, "_NET_SUPPORTING_WM_CHECK", XA_WINDOW, &len);
  char *wm = check && len ? prop(*check, "_NET_WM_NAME", XInternAtom(dpy, "UTF8_STRING", False), &len) : NULL, cm[32];
  snprintf(cm, sizeof cm, "_NET_WM_CM_S%d", scr);
  printf("%s%s %d, %s %s, %dx%d depth %d, compositor %s\n", lab("server"), ServerVendor(dpy), VendorRelease(dpy),
         getenv("WAYLAND_DISPLAY") ? "XWayland" : "X11", DisplayString(dpy), DisplayWidth(dpy, scr),
         DisplayHeight(dpy, scr), DefaultDepth(dpy, scr),
         XGetSelectionOwner(dpy, XInternAtom(dpy, cm, False)) ? "running" : "none");
  printf("%s%s\n", lab("wm"), wm ? wm : "unknown (no EWMH; window queries need _NET_CLIENT_LIST)");
  if (wm)
    XFree(wm);
  if (check)
    XFree(check);
  XRRMonitorInfo *m = XRRGetMonitors(dpy, root, True, &n);
  for (int i = 0; i < n; i++) {
    char *name = XGetAtomName(dpy, m[i].name);
    printf("%s%s%s: %dx%d%+d%+d px, %dx%d mm\n", lab("display"), name ? name : "?", m[i].primary ? " (primary)" : "",
           m[i].width, m[i].height, m[i].x, m[i].y, m[i].mwidth, m[i].mheight);
    if (name)
      XFree(name);
  }
  if (m)
    XRRFreeMonitors(m);
}

static const Backend x11 = {.name = "X11",
                            .init = x11_init,
                            .screens = x11_screens,
                            .windows = x11_windows,
                            .focused = x11_focused,
                            .grab = x11_grab,
                            .overlay = x11_overlay,
                            .info = x11_info,
                            .cuts_windows = true};
#endif // HAVE_X11

static const Backend *const backends[] = {
#ifdef HAVE_WAYLAND
    &wayland,
#endif
#if defined(HAVE_DBUS) && defined(HAVE_ZLIB)
    &portal,
#endif
#ifdef HAVE_X11
    &x11,
#endif
    NULL};

static const char *clip_method(void) {
#ifdef HAVE_WAYLAND
  if (wl_connect() && wl.seat && (wl.ext_dc || wl.wlr_dc))
    return wl.ext_dc ? "Wayland ext-data-control" : "Wayland wlr-data-control";
#endif
#ifdef HAVE_X11
  if (dpy)
    return getenv("WAYLAND_DISPLAY") ? "X11 CLIPBOARD selection via XWayland" : "X11 CLIPBOARD selection";
#endif
  return "none";
}

static bool clip(const Buf *data, const char *mime, const Image *im) {
  const char *text[] = {"text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "STRING", "TEXT", NULL},
             *image[] = {mime, NULL};
  const char *const *mimes = im ? image : text;
  (void)data, (void)mimes;
#ifdef HAVE_WAYLAND
  if (wl_connect() && wl.seat && (wl.ext_dc || wl.wlr_dc) && clipboard_wayland(data->p, data->n, mimes))
    return note("copied with Wayland data-control"), true;
#endif
#ifdef HAVE_X11
  if (clipboard_x11(data->p, data->n, mimes))
    return note("copied with the X11 CLIPBOARD selection"), true;
#endif
  return false;
}
#endif

#ifdef _WIN32
static int cpus(void) {
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  return si.dwNumberOfProcessors;
}
static void nap(double s) { Sleep((DWORD)(s * 1000)); }
#else
static int cpus(void) {
  long n = sysconf(_SC_NPROCESSORS_ONLN);
  return n > 0 ? (int)n : 1;
}
static void nap(double s) { nanosleep(&(struct timespec){(time_t)s, (long)((s - (time_t)s) * 1e9)}, NULL); }
#endif

#include "../common/terminal.h"

static const Backend *be;
static Win ws[512]; // The window list is ordered front to back.

static bool screen(int i, Box *r) {
  Box s[16];
  int n = be->screens(s, 16);
  if (!n || i >= n)
    return false;
  *r = s[i < 0 ? 0 : i];
  for (int k = 1; i < 0 && k < n; k++)
    *r = unite(*r, s[k]);
  return true;
}

static int show(void) {
  Box s[16];
  int n = be->screens(s, 16);
  bool terminal = imtools_terminal_stream(stdout);
  if (terminal && n)
    printf("%sScreens%s\n", OUT(BOLD), OUT(RESET));
  for (int i = 0; i < n; i++)
    printf(":%-11d %dx%d%+d%+d\n", i, s[i].w, s[i].h, s[i].x, s[i].y);
  bool screens = n > 0;
  n = be->windows(ws, 512);
  if (terminal && n)
    printf("%s%sWindows%s\n", screens ? "\n" : "", OUT(BOLD), OUT(RESET));
  for (int i = 0; i < n; i++) {
    char geometry[64] = "-", title[sizeof ws[i].title];
    Box r = ws[i].r;
    if (r.w)
      snprintf(geometry, sizeof geometry, "%dx%d%+d%+d", r.w, r.h, r.x, r.y);
    printf("%-12" PRId64 " %-20s %s\n", ws[i].id, geometry, im_terminal_name(ws[i].title, title, sizeof title));
  }
  if (terminal && !screens && !n)
    puts("This desktop has no screens or windows to list. Use pst @ to choose a capture interactively.");
  return 0;
}

static bool parse_region(const char *s, Box *r) {
  char *rest;
  long v[4]; // Bounded coordinates keep rectangle sums within the signed range.
  const char *p = s;
  for (int i = 0; i < 4; i++) {
    v[i] = strtol(p, &rest, 10);
    if (rest == p || v[i] < -(1L << 28) || v[i] > (1L << 28) || (i < 2 && v[i] <= 0) || (i == 0 && *rest != 'x') ||
        (i > 0 && i < 3 && *rest != '+' && *rest != '-'))
      break;
    p = rest + (i == 0);
    if (i == 3 && !*rest)
      return *r = (Box){v[2], v[3], v[0], v[1]}, true;
  }
  return false;
}

static bool resolve(const char *s, Box *r, int64_t *win) {
  *win = 0;
  if (!s || !strcmp(s, ":")) {
    if (!screen(-1, r))
      *r = (Box){0, 0, 1 << 30, 1 << 30};
    return true;
  }
  char *rest = "";
  if (s[0] == ':') {
    long n = strtol(s + 1, &rest, 10);
    return isdigit((unsigned char)s[1]) && !*rest && n < 16 && screen((int)n, r);
  }
  if (parse_region(s, r))
    return true;
  rest = "";
  bool dot = !strcmp(s, ".");
  errno = 0;
  int64_t id = dot ? be->focused() : strtoimax(s, &rest, 10);
  if (!dot && rest != s && !*rest && errno == ERANGE)
    return false;
  if (id == -1 && dot)
    return *win = -1, true;
  int n = be->windows(ws, 512), best = -1, second = -1;
  double score[512];
  if (dot || (rest != s && !*rest)) {
    for (int i = 0; i < n; i++)
      if (ws[i].id == id)
        return *r = ws[i].r, *win = id, true;
    return false;
  }
  for (int i = 0; i < n; i++) { // The frontmost window wins when scores are equal.
    const char *rest_of_title = strstr(ws[i].title, ": ");
    bool untitled = rest_of_title && !rest_of_title[2], tiny = ws[i].r.w && (double)ws[i].r.w * ws[i].r.h < 40000;
    score[i] = fuzzy(ws[i].title, s) - 0.05 * i - 15 * untitled -
               20 * tiny; // Prefer substantial windows with meaningful titles.
    if (score[i] <= 0)
      continue;
    if (best < 0 || score[i] > score[best])
      second = best, best = i;
    else if (second < 0 || score[i] > score[second])
      second = i;
  }
  if (best < 0)
    return false;
  note("'%s' matched \"%s\" (score %.0f)", s, ws[best].title, score[best]);
  if (second >= 0)
    note("runner-up \"%s\" (score %.0f)", ws[second].title, score[second]);
  return *r = ws[best].r, *win = ws[best].id, true;
}

#include "../common/config.h"
#include "../common/publish.h"
#include "../common/viewer.h"

typedef struct {
  enum { TO_FILE, TO_STDOUT, TO_CLIPBOARD, TO_IM } kind;
  int fmt;
  bool unnamed;
  char path[1024];
} Dest;

static bool path_separator(char c) {
#ifdef _WIN32
  return c == '/' || c == '\\';
#else
  return c == '/';
#endif
}

// Escape literal percent signs while preserving supported strftime conversions.
static size_t pattern(char *o, size_t at, size_t cap, const char *s, size_t n) {
  if (at >= cap)
    return cap;
  for (size_t i = 0; i < n; i++) {
    bool code = s[i] == '%' && i + 1 < n && strchr("aAbBCcdDeFgGHIjmMnprRStTuUVwWxXyYzZ%", s[i + 1]);
    size_t need = s[i] == '%' ? 2 : 1;
    if (at >= cap || need >= cap - at)
      return cap;
    o[at++] = s[i];
    if (code)
      o[at++] = s[++i];
    else if (s[i] == '%')
      o[at++] = '%';
  }
  return o[at] = 0, at;
}

static bool parse_dest(const char *s, Dest *d) {
  if (!s)
    s = "";
  if (!strcmp(s, "im")) {
    *d = (Dest){.kind = TO_IM, .fmt = PNG};
    return true;
  }
  d->kind = (s[0] == '-' || s[0] == '+') && (!s[1] || s[1] == '.') ? (s[0] == '-' ? TO_STDOUT : TO_CLIPBOARD) : TO_FILE;
  const char *base = s + strlen(s);
  while (base > s && !path_separator(base[-1]))
    base--;
  const char *dot = d->kind == TO_FILE ? strrchr(base, '.') : (s[0] ? strchr(s, '.') : NULL);
  if ((d->fmt = dot ? format_of(dot + 1) : PNG) < 0)
    return false;
  d->unnamed = !*base || base == dot;
  size_t at = pattern(d->path, 0, sizeof d->path, s, base - s);
  if (at >= sizeof d->path)
    return d->fmt = -2, false;
  at = d->unnamed ? at + snprintf(d->path + at, sizeof d->path - at, "pst-%%Y%%m%%d-%%H%%M%%S")
                  : pattern(d->path, at, sizeof d->path, base, strlen(base));
  if (at >= sizeof d->path)
    return d->fmt = -2, false;
  if (d->unnamed || !dot)
    at += snprintf(d->path + at, sizeof d->path - at, ".%s", imtools_format_ext[d->fmt]);
  return at < sizeof d->path ? true : (d->fmt = -2, false);
}

static bool is_dest(const char *s) {
  size_t n = strlen(s);
  const char *dot = strrchr(s, '.');
  return !strcmp(s, "im") || ((s[0] == '-' || s[0] == '+') && (!s[1] || s[1] == '.')) ||
         (n && path_separator(s[n - 1])) || (dot && dot != s + n - 1 && format_of(dot + 1) >= 0);
}

static bool write_file(const char *path, const Buf *data, bool unnamed) {
  char temp[1200];
#ifdef _WIN32
  unsigned long pid = GetCurrentProcessId();
  const char *separators = "/\\:";
#else
  unsigned long pid = (unsigned long)getpid();
  const char *separators = "/";
#endif
  size_t dir = strlen(path);
  while (dir && !strchr(separators, path[dir - 1]))
    dir--;
  FILE *f = NULL;
  for (unsigned i = 0; i < 100 && !f; i++) {
    int n = snprintf(temp, sizeof temp, "%.*s.pst-%lu-%u.tmp", (int)dir, path, pid, i);
    if (n < 0 || (size_t)n >= sizeof temp) {
      errno = ENAMETOOLONG;
      return false;
    }
#ifdef _WIN32
    f = fopen(temp, "wbx");
#else
    int fd = open(temp, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) {
      f = fdopen(fd, "wb");
      if (!f) {
        int error = errno;
        close(fd), remove(temp);
        errno = error;
        return false;
      }
    }
#endif
    if (!f && errno != EEXIST)
      return false;
  }
  if (!f)
    return false;
  errno = 0;
  bool ok = fwrite(data->p, 1, data->n, f) == data->n && !fflush(f);
#ifdef _WIN32
  ok = ok && !_commit(_fileno(f));
#else
  ok = ok && !fsync(fileno(f));
#endif
  int error = ok ? 0 : errno ? errno : EIO;
  if (fclose(f) && ok)
    ok = false;
  if (ok && unnamed)
    ok = imtools_publish_new(temp, path);
  else if (ok) {
#ifdef _WIN32
    ok = MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) {
      DWORD code = GetLastError();
      switch (code) {
      case ERROR_ACCESS_DENIED:
      case ERROR_SHARING_VIOLATION:
        errno = EACCES;
        break;
      case ERROR_PATH_NOT_FOUND:
      case ERROR_FILE_NOT_FOUND:
        errno = ENOENT;
        break;
      case ERROR_DISK_FULL:
        errno = ENOSPC;
        break;
      default:
        errno = EIO;
      }
    }
#else
    ok = rename(temp, path) == 0;
#endif
  }
  if (!ok && !error)
    error = errno ? errno : EIO;
  remove(temp);
  errno = error;
  return ok;
}

static int save(const Dest *d, const Image *im, const Buf *data, bool silent) {
  if (d->kind == TO_IM) {
    char error[256];
    if (!imtools_open_viewer_rgb(im->w, im->h, im->rgb, error, sizeof error))
      return die("%s", error);
    if (!silent)
      puts("Opened in im");
    return 0;
  }
  if (d->kind == TO_CLIPBOARD)
    return clip(data, format_mime[d->fmt], im) ? 0 : die("no clipboard available");
  if (d->kind == TO_STDOUT)
    return fwrite(data->p, 1, data->n, stdout) == data->n && !fflush(stdout)
               ? 0
               : die("cannot write image to standard output");
  char path[1100];
  time_t now = time(NULL);
  struct tm *local = localtime(&now);
  size_t n = local ? strftime(path, 1024, d->path, local) : 0;
  if (!n)
    return die("bad destination: %s", d->path);
  size_t stem = strrchr(path, '.') - path;
  for (int k = 1; k < 100; k++) {
    if (k > 1 &&
        snprintf(path + stem, sizeof path - stem, "-%d.%s", k, imtools_format_ext[d->fmt]) >= (int)(sizeof path - stem))
      return die("numbered destination is too long: %s", d->path);
    if (write_file(path, data, d->unnamed)) {
      if (!silent && (puts(path) == EOF || fflush(stdout)))
        return die("saved '%s' but cannot report its path: %s", path, strerror(errno));
      return 0;
    }
    if (!d->unnamed || errno != EEXIST)
      break;
  }
  return die("cannot write '%s': %s", path, strerror(errno));
}

static int save_color(const uint8_t rgb[3], bool silent, bool no_copy) {
  char hex[8];
  snprintf(hex, sizeof hex, "#%02x%02x%02x", rgb[0], rgb[1], rgb[2]);
  if ((!silent && printf("%s rgb(%d, %d, %d)\n", hex, rgb[0], rgb[1], rgb[2]) < 0) || fflush(stdout))
    return die("cannot print picked color");
  if (!no_copy && !clip(&(Buf){(uint8_t *)hex, 7, 7}, "text/plain;charset=utf-8", NULL))
    return die("could not copy %s", hex);
  return 0;
}

static int pick(bool color, Image *out, uint8_t rgb[3], Box *selection) {
  if (be->native_pick) {
    if (selection)
      return die("the desktop picker cannot return a fixed recording region"), -1;
    return be->native_pick(color, out, rgb);
  }
  if (!be->overlay)
    return die("%s has no interactive picker", be->name), -1;
  Box view = {0}, screens[16];
  Image frame = {0};
  int nwins = 0;
  bool with_window_sizes = !selection && !color && be->picker_frame;
  const char *setup_error = NULL;
#ifdef HAVE_WAYLAND
  if (be == &wayland && (!wl.layer_shell || !wl.compositor || !wl.seat))
    setup_error = "this compositor has no wlr-layer-shell for the picker";
#endif
  if (!setup_error && !screen(-1, &view))
    setup_error = "cannot capture the picker background";
  if (!setup_error) {
    if (with_window_sizes)
      nwins = be->windows(ws, 512);
    bool grabbed = with_window_sizes ? be->picker_frame(view, &frame, ws, nwins) : be->grab(view, 0, &frame);
    if (!grabbed)
      setup_error = "cannot capture the picker background";
  }
  if (setup_error) {
    free(frame.rgb);
#ifdef HAVE_WAYLAND
    if (be == &wayland) {
      if (selection)
        return die("%s for recording; use WxH+X+Y or omit the source to choose a monitor", setup_error), -1;
#if defined(HAVE_DBUS) && defined(HAVE_ZLIB)
      if (portal_init()) {
        note("%s; opening the desktop picker", setup_error);
        return portal_pick(color, out, rgb);
      }
#endif
    }
#endif
    return die("%s", setup_error), -1;
  }
  if (empty(view) || !frame.rgb || frame.w > 32768 || frame.h > 32768 || !image_bytes_ok(frame.w, frame.h, 4))
    return free(frame.rgb), die("invalid or oversized picker frame"), -1;
  if (!with_window_sizes && !color)
    nwins = be->windows(ws, 512);
  int nscreens = be->screens(screens, 16);
  if (!picker_open(frame, view, ws, nwins, screens, nscreens,
                   color       ? PICK_SAMPLE
                   : selection ? PICK_RECORDING
                               : PICK_SCREENSHOT,
                   be->cuts_windows))
    return free(frame.rgb), die("out of memory for picker"), -1;
  int result = be->overlay() ? picker.result : -1;
  if (result == PICK_COLOR) {
    uint32_t c = picker_color();
    rgb[0] = c >> 16, rgb[1] = c >> 8, rgb[2] = c;
  } else if (selection && result == PICK_REGION) {
    *selection = picker_desktop_box(picker.region);
  } else if (selection && result == PICK_WINDOW) {
    *selection = ws[picker.window].r;
  } else if (result == PICK_REGION) {
    *out = crop(frame, picker.region);
    note("picked region %dx%d", out->w, out->h);
  } else if (result == PICK_WINDOW) {
    const Win *win = &ws[picker.window];
    if (be->cuts_windows)
      *out = crop(frame, meet(picker_box(win->r), (Box){0, 0, frame.w, frame.h}));
    else if (!be->grab(win->r, win->id, out))
      result = -1;
    if (result > 0)
      note("picked window \"%s\"", win->title);
  }
  picker_close();
  free(frame.rgb);
  return result;
}

#ifdef HAVE_WAYLAND
static bool record_wl_grab(Box region, Image *out) { return wl_grab(region, 0, out); }
#endif

int pst_record_source(const char *source, RecordOptions *opts) {
  opt.cursor = opts->cursor;
#if defined(__APPLE__) || defined(_WIN32)
  if (backends[0]->init())
    be = backends[0];
  else
    return die("screen recording is unavailable");
#else
  const char *wayland_display = getenv("WAYLAND_DISPLAY");
  bool wayland_session = wayland_display && *wayland_display;
  if (wayland_session) {
    bool picker_available = false;
#ifdef HAVE_WAYLAND
    if (wl_connect()) {
      be = &wayland;
      if (wl_init() && screen(0, &opts->fallback_region)) {
        opts->grab = record_wl_grab;
        picker_available = wl.layer_shell && wl.seat && wl.compositor;
      }
    }
#endif
    if (source && !strcmp(source, "@") && !picker_available)
      return die("no Wayland region picker available; use WxH+X+Y or omit the source to choose a monitor");
  }
#ifdef HAVE_X11
  else if (x11.init())
    be = &x11;
#endif
#endif
  if (!source)
    return 0;
  if (!be) {
    if (parse_region(source, &opts->region))
      return 0;
    return die("no screen capture backend available to select '%s'", source);
  }
  if (!strcmp(source, "@")) {
    Image ignored = {0};
    uint8_t rgb[3] = {0};
    stop_picker = opts->stopped;
    int result = pick(false, &ignored, rgb, &opts->region);
    stop_picker = NULL;
    if (result <= PICK_CANCEL)
      return 1;
  } else {
    int64_t win = 0;
    if (!resolve(source, &opts->region, &win) || empty(opts->region))
      return die("cannot determine recording geometry for '%s' (see pst -l)", source);
    if (source[0] == ':' && source[1])
      opts->display = atoi(source + 1);
  }
  Box bounds;
  if (screen(-1, &bounds))
    opts->region = meet(opts->region, bounds);
  else if (!strcmp(source, ":"))
    return die("cannot enumerate screens for ':'; omit the source to use the desktop chooser");
  if (empty(opts->region))
    return die("the selected region is outside the desktop");
  return 0;
}

static bool im_writers(bool available[IMTOOLS_FMT_COUNT]) {
  uint8_t *bytes;
  size_t size;
  if (!pst_im_formats(&bytes, &size))
    return false;
  for (char *line = strtok((char *)bytes, "\r\n"); line; line = strtok(NULL, "\r\n")) {
    int f = format_of(line);
    if (f >= 0)
      available[f] = true;
  }
  free(bytes);
  return true;
}

// Probe native encoders and ask the installed im which formats it can write.
static void encoder_info(bool names_only) {
  bool delegated[IMTOOLS_FMT_COUNT] = {0};
  im_writers(delegated);
  uint8_t px[16 * 16 * 3];
  for (size_t i = 0; i < sizeof px; i++)
    px[i] = i * 7;
  Image probe = {16, 16, px};
  for (int f = 0; f < IMTOOLS_FMT_COUNT; f++) {
    if (!encoders[f][0].fn && !delegated[f])
      continue;
    if (!names_only)
      printf("%-9s", imtools_format_ext[f]);
    bool available = delegated[f];
    for (int i = 0; i < 3 && encoders[f][i].fn; i++) {
      const char *name = encoders[f][i].name ? encoders[f][i].name : OS_CODEC;
      if (!name)
        continue;
      Buf b = {0};
      bool ok = encoders[f][i].fn(f, &probe, 90, &b);
      available |= ok;
      if (!names_only)
        printf(" %s %s", name, ok ? "yes" : "no");
      free(b.p);
    }
    if (names_only) {
      if (available)
        puts(imtools_format_ext[f]);
    } else {
      if (delegated[f] && (!encoders[f][0].fn || f == JXL || f == AVIF))
        fputs(" im yes", stdout);
      putchar('\n');
    }
  }
}

static int show_info(void) {
  printf("%s%s\n%s", lab("pst"), VERSION, lab("backends"));
  bool tried = true; // Backends preceding the active backend have already failed initialization.
  for (int i = 0; backends[i]; i++)
    if (backends[i] == be)
      printf(" %s (in use)", be->name), tried = false;
    else
      printf(" %s %s", backends[i]->name, !tried && backends[i]->init() ? "yes" : "no");
  printf("\n%s%s\n", lab("clipboard"), clip_method());
  if (be && be->info)
    be->info();
  Box s[16];
  int n = be ? be->screens(s, 16) : 0;
  for (int i = 0; i < n; i++)
    printf("screen    :%d %dx%d%+d%+d\n", i, s[i].w, s[i].h, s[i].x, s[i].y);
  encoder_info(false);
  return 0;
}

static int usage(const char *fmt, const char *arg) {
  fputs("pst: ", stderr), fprintf(stderr, fmt, arg), fputc('\n', stderr);
  fputs("Try 'pst help' for usage and topics.\n", stderr);
  return 2;
}

static void capture_setting(const char *key, const char *value, void *context) {
  int *quality = context;
  if (!strcmp(key, "pst.quality"))
    *quality = imtools_config_int(value, 1, 100, *quality);
}

static int capture_command(int argc, char **argv) {
  if (argc == 2 && !strcmp(argv[1], "--formats")) {
    encoder_info(true);
    return ferror(stdout) || fflush(stdout) ? 1 : 0;
  }
  if (argc == 2 && !strcmp(argv[1], "config"))
    return imtools_print_config_path();
  if (argc > 1 && (!strcmp(argv[1], "help") || help_flag(argv[1])))
    return pst_help(argc - 2, argv + 2);
  if (argc == 3 && strcmp(argv[1], "--") && help_flag(argv[2]) && pst_help_topic(argv[1]))
    return 0;
  if (argc > 1 && !strcmp(argv[1], "record"))
    return pst_record_command(argc - 2, argv + 2);
  elapsed();
  opt.color_out = imtools_terminal_color(stdout), opt.color_err = imtools_terminal_color(stderr);
  static const struct {
    const char *name;
    char flag;
    bool arg;
  } longs[] = {{"cursor", 'c', 0}, {"delay", 'd', 1},      {"quality", 'q', 1}, {"info", 'i', 0},
               {"list", 'l', 0},   {"pick-color", 'p', 0}, {"no-copy", 'N', 0}, {"copy", 'C', 0},
               {"silent", 's', 0}, {"verbose", 'v', 0},    {"help", 'h', 0},    {"version", 'V', 0}};
  const char *arg[2] = {0};
  int npos = 0, quality = 90;
  imtools_config_load(capture_setting, &quality);
  double delay = 0;
  bool list = false, info = false, color = false, no_copy = false, silent = false, options = true;
  bool copy = false;
  for (int i = 1; i < argc; i++) {
    char *a = argv[i], flags[2] = {0}, *val = NULL, *shorts = a + 1;
    if (options && !strcmp(a, "--")) {
      options = false;
      continue;
    }
    if (!options || a[0] != '-' || !a[1] || a[1] == '.') {
      if (npos == 2)
        return usage("unexpected argument '%s'", a);
      arg[npos++] = a;
      continue;
    }
    if (a[1] == '-') {
      size_t n = strcspn(a + 2, "=");
      int k = -1;
      for (int j = 0; j < (int)(sizeof longs / sizeof *longs); j++)
        if (strlen(longs[j].name) == n && !strncmp(a + 2, longs[j].name, n))
          k = j;
      if (k < 0)
        return usage("unknown option '%s'", a);
      if (!longs[k].arg && a[2 + n])
        return usage("option '%s' takes no value", a);
      flags[0] = longs[k].flag, val = longs[k].arg ? (a[2 + n] ? a + 3 + n : i + 1 < argc ? argv[++i] : NULL) : NULL;
      shorts = flags;
    }
    for (char *p = shorts; *p; p++) {
      char c = *p;
      if (c == 'd' || c == 'q') {
        if (!val)
          val = p[1] ? p + 1 : i + 1 < argc ? argv[++i] : NULL;
        if (!val)
          return usage(c == 'd' ? "option '-d, --delay' needs a value" : "option '-q, --quality' needs a value", "");
        char *end;
        double v = strtod(val, &end);
        if (*end || end == val || !(v >= 0 && v <= 604800) || (c == 'q' && (v < 1 || v > 100 || v != (int)v)))
          return usage(c == 'd' ? "bad delay '%s' (seconds)" : "bad quality '%s' (1-100)", val);
        if (c == 'd')
          delay = v;
        else
          quality = (int)v;
        break;
      }
      switch (c) {
      case 'c':
        opt.cursor = true;
        break;
      case 'i':
        info = true;
        break;
      case 'l':
        list = true;
        break;
      case 'p':
        color = true;
        break;
      case 's':
        silent = true;
        break;
      case 'N':
        if (shorts != flags)
          return usage("unknown option '-%s'", "N");
        no_copy = true;
        break;
      case 'C':
        if (shorts != flags)
          return usage("unknown option '-%s'", "C");
        copy = true;
        break;
      case 'v':
        opt.verbose = true;
        break;
      case 'h':
        return pst_help(0, NULL);
      case 'V':
        return puts("pst " VERSION), 0;
      default:
        return usage("unknown option '-%s'", (char[]){c, 0});
      }
    }
  }
  if (no_copy && (!color || silent))
    return usage("--no-copy requires -p and cannot be used with -s%s", "");
  if (npos == 1 && is_dest(arg[0]))
    arg[1] = arg[0], arg[0] = NULL;
  Dest dest;
  if (!parse_dest(arg[1], &dest))
    return usage(dest.fmt == -2 ? "destination too long: '%s'"
                                : "unknown screenshot format in '%s' (run pst --formats)",
                 arg[1]);
  if (copy && (color || list || info || dest.kind == TO_CLIPBOARD))
    return usage("%s requires a screenshot with a file, stdout, or im destination", "--copy");
  if (!copy && !list && !info && !color && !encoders[dest.fmt][0].fn) {
    char exe[4096];
    imtools_find_im(exe, sizeof exe);
    if (!*exe)
      return die("saving %s requires im; install it beside pst or on PATH", imtools_format_ext[dest.fmt]);
    if (delay || (arg[0] && !strcmp(arg[0], "@"))) {
      bool writers[IMTOOLS_FMT_COUNT] = {0};
      if (im_writers(writers) && !writers[dest.fmt])
        return die("im has no %s writer; run pst --formats to list installed writers", imtools_format_ext[dest.fmt]);
    }
  }
  opt.info = info, opt.list = list;
  for (int i = 0; backends[i] && !be; i++)
    if (backends[i]->init())
      be = backends[i];
    else
      note("%s capture unavailable", backends[i]->name);
  if (info)
    return show_info();
  if (!be)
    return die("no screen capture backend is available (use -v for details)");
  note("capturing with %s", be->name);
  if (list)
    return show();
  if (delay > 0)
    nap(delay);
  Image im;
  bool choosing = color || (arg[0] && !strcmp(arg[0], "@"));
  if (!choosing) {
    Box r = {0}, all;
    int64_t win;
    bool resolved = resolve(arg[0], &r, &win);
#ifdef HAVE_WAYLAND
    bool focus_fallback = be == &wayland && arg[0] && !strcmp(arg[0], ".");
    if (focus_fallback && (!wl.top_src || !wl.copy_mgr))
      resolved = false;
#else
    bool focus_fallback = false;
#endif
    if (resolved) {
      if (!win && screen(-1, &all))
        r = meet(r, all);
      if (!win && empty(r))
        return die("nothing to capture");
      if (!be->grab(r, win, &im)) {
        if (!focus_fallback)
          return die("capture failed");
        choosing = true;
      }
    } else if (focus_fallback)
      choosing = true;
    else
      return die("no screen or window matches '%s' (see pst -l)", arg[0]);
  }
  if (choosing) {
    uint8_t rgb[3];
    int got = pick(color, &im, rgb, NULL);
    if (got == PICK_CANCEL)
      note("cancelled");
    if (got <= PICK_CANCEL)
      return 1;
    if (got == PICK_COLOR)
      return save_color(rgb, silent, no_copy);
  }
  note("captured %dx%d", im.w, im.h);
  if (im.w <= 0 || im.h <= 0 || !image_bytes_ok(im.w, im.h, 3) || !im.rgb)
    return free(im.rgb), die("invalid or oversized capture");

#ifndef _WIN32
  if (copy && dest.kind != TO_IM)
    signal(SIGPIPE, SIG_IGN); // A closed output pipe must not prevent the clipboard attempt.
#endif
  const Dest clipboard = {.kind = TO_CLIPBOARD, .fmt = PNG};
  const Dest *outputs[] = {&dest, &clipboard};
  int count = copy ? 2 : 1;
  Buf data = {0};
  int status = 0, fmt = -1;
  bool encoded = false;
  for (int i = 0; i < count; i++) {
    const Dest *output = outputs[i];
    if (output->kind == TO_IM) {
      if (save(output, &im, NULL, silent))
        status = 1;
      continue;
    }
    if (fmt != output->fmt) {
      free(data.p);
      data = (Buf){0};
      fmt = output->fmt;
      encoded = encode(fmt, &im, quality, &data);
      if (!encoded) {
        if (fmt == IMTOOLS_FMT_ICO && (im.w > 256 || im.h > 256))
          status = die("ICO accepts images up to 256 by 256 pixels; this capture is %dx%d", im.w, im.h);
        else if (fmt == IMTOOLS_FMT_ICNS && (im.w != im.h || im.w < 16 || im.w > 1024 || (im.w & (im.w - 1))))
          status = die("ICNS needs a square image of 16, 32, 64, 128, 256, 512 or 1024 pixels; this capture is %dx%d",
                       im.w, im.h);
        else
          status = die("cannot encode %s; run pst --formats to list installed writers", imtools_format_ext[fmt]);
      }
    }
    if (!encoded)
      continue;
#if !defined(__APPLE__) && !defined(_WIN32)
    if (i + 1 == count) {
      free(im.rgb); // The Linux clipboard process needs only the encoded bytes after capture.
      im.rgb = NULL;
    }
#endif
    if (save(output, &im, &data, silent))
      status = 1;
  }
  free(im.rgb), free(data.p);
  return status;
}

int main(int argc, char **argv) {
#ifdef __APPLE__
  if ((argc == 1 || (argc == 2 && !strncmp(argv[1], "-psn_", 5))) &&
      [NSBundle.mainBundle.bundleIdentifier isEqualToString:@"org.imtools.pst"]) {
    @autoreleasepool {
      char *capture[] = {argv[0], "@", "im", NULL};
      finder_launch = true;
      int status = capture_command(3, capture);
      if (status && *finder_error) {
        [NSApplication sharedApplication];
        NSAlert *alert = [NSAlert new];
        alert.messageText = @"Could not complete the capture";
        alert.informativeText = @(finder_error);
        [NSApp activateIgnoringOtherApps:YES];
        [alert runModal];
      }
      return status;
    }
  }
#endif
  return capture_command(argc, argv);
}
