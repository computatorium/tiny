#include "im.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static unsigned le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void put16(buf *o, unsigned v) { buf_put(o, (uint8_t[]){(uint8_t)v, (uint8_t)(v >> 8)}, 2); }
static void put32(buf *o, uint32_t v) { put16(o, v & 0xffff), put16(o, v >> 16); }

// BMP reads 1-, 4-, 8-, 16-, 24-, and 32-bit images, including bitfields and indexed RLE.
static int mask_shift(uint32_t m) {
  int s = 0;
  while (m && !(m & 1))
    m >>= 1, s++;
  return s;
}
static uint8_t masked(uint32_t v, int shift, uint32_t max) {
  uint32_t x = (v >> shift) & max;
  return max == 0 ? 255 : max == 255 ? (uint8_t)x : (uint8_t)(((uint64_t)x * 255 + max / 2) / max);
}
static int bmp_rle(const uint8_t *s, size_t n, const uint8_t *pal, int colors, int bpp, int w, int h, uint8_t *out) {
  int x = 0, y = 0;
  while (n >= 2) {
    int count = s[0], value = s[1], literal = !count;
    s += 2, n -= 2;
    if (literal && value == 1)
      return 0;
    if (y >= h)
      return -1;
    if (literal && !value) {
      x = 0, y++;
      continue;
    }
    if (literal && value == 2) {
      if (n < 2 || s[0] > w - x || s[1] >= h - y)
        return -1;
      x += s[0], y += s[1], s += 2, n -= 2;
      continue;
    }
    if (literal)
      count = value;
    size_t bytes = literal ? (size_t)(bpp == 4 ? (count + 1) / 2 : count) : 0;
    bytes += bytes % 2;
    if (count > w - x || bytes > n)
      return -1;
    uint8_t *p = out ? out + ((size_t)(h - 1 - y) * w + x) * 4 : NULL;
    for (int i = 0; i < count; i++) {
      int index = literal ? s[bpp == 4 ? i / 2 : i] : value;
      if (bpp == 4)
        index = i % 2 ? index & 15 : index >> 4;
      if (index >= colors)
        return -1;
      if (p) {
        const uint8_t *c = pal + 4 * index;
        p[0] = c[2], p[1] = c[1], p[2] = c[0], p[3] = 255, p += 4;
      }
    }
    x += count, s += bytes, n -= bytes;
  }
  return -1;
}
int bmp_dec(const uint8_t *d, size_t n, img *o) {
  if (n < 26 || d[0] != 'B' || d[1] != 'M')
    return -1;
  uint32_t off = le32(d + 10), hs = le32(d + 14);
  int core = hs == 12, w, h, bpp, comp = 0;
  if ((uint64_t)hs + 14 > n || (!core && (hs < 40 || n < 54)))
    return -1;
  w = core ? (int)le16(d + 18) : (int)le32(d + 18), h = core ? (int)le16(d + 20) : (int)le32(d + 22);
  bpp = (int)le16(d + (core ? 24 : 28));
  if (!core)
    comp = (int)le32(d + 30);
  int down = h < 0;
  if (h == INT_MIN)
    return -1;
  h = abs(h);
  if (!img_size_ok(w, h) || le16(d + (core ? 22 : 26)) != 1 ||
      (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32))
    return -1;
  uint32_t m[4] = {0xff0000, 0xff00, 0xff, 0};
  int rle = !down && ((comp == 1 && bpp == 8) || (comp == 2 && bpp == 4));
  if (bpp == 16)
    m[0] = 0x7c00, m[1] = 0x3e0, m[2] = 0x1f;
  // Bitfield masks follow a 40-byte header or sit inside a longer one.
  if (comp == 3 || comp == 6) {
    int nm = comp == 6 || hs >= 56 ? 4 : 3;
    uint64_t masks_end = 54u + 4u * nm;
    if ((bpp != 16 && bpp != 32) || (hs != 40 && hs < 40u + 4u * nm) || masks_end > n || masks_end > off)
      return -1;
    for (int i = 0; i < nm; i++)
      m[i] = le32(d + 54 + 4 * i);
  } else if (comp && !rle)
    return -1;
  int shifts[4];
  uint32_t used = 0, maxima[4];
  for (int i = 0; i < 4; i++) {
    shifts[i] = mask_shift(m[i]);
    maxima[i] = m[i] >> shifts[i];
    if (comp && ((i < 3 && !m[i]) || (bpp == 16 && m[i] > 0xffff) || (m[i] & used) || (maxima[i] & (maxima[i] + 1))))
      return -1;
    used |= m[i];
  }
  size_t stride = ((size_t)w * bpp + 31) / 32 * 4;
  const uint8_t *pal = d + 14 + hs;
  int pe = core ? 3 : 4, colors = bpp <= 8 ? 1 << bpp : 0;
  if (!core && colors && le32(d + 46)) {
    if (le32(d + 46) > (unsigned)colors)
      return -1;
    colors = (int)le32(d + 46);
  }
  if (off > n || (size_t)(pal - d) + (size_t)colors * pe > off)
    return -1;
  if (rle) {
    uint32_t size = le32(d + 34);
    size_t len = size ? size : n - off;
    if (len > n - off || bmp_rle(d + off, len, pal, colors, bpp, w, h, NULL) || img_alloc(o, w, h))
      return -1;
    uint8_t bg[4] = {pal[2], pal[1], pal[0], 255};
    for (size_t i = 0, pixels = (size_t)w * h; i < pixels; i++)
      memcpy(o->p + i * 4, bg, 4);
    return bmp_rle(d + off, len, pal, colors, bpp, w, h, o->p);
  }
  if (stride > (n - off) / (size_t)h || img_alloc(o, w, h))
    return -1;
  int alpha = 0,
      bgra = bpp == 32 && m[0] == 0xff0000 && m[1] == 0xff00 && m[2] == 0xff && (m[3] == 0xff000000 || !m[3]);
  for (int y = 0; y < h; y++) {
    const uint8_t *s = d + off + stride * (down ? y : h - 1 - y);
    uint8_t *p = o->p + (size_t)y * w * 4;
    for (int x = 0; x < w; x++, p += 4) {
      if (bpp <= 8) {
        int index = (s[x * bpp / 8] >> (8 - bpp - x * bpp % 8)) & ((1 << bpp) - 1);
        if (index >= colors) {
          free(o->p);
          return -1;
        }
        const uint8_t *c = pal + pe * index;
        p[0] = c[2], p[1] = c[1], p[2] = c[0], p[3] = 255;
      } else if (bpp == 24)
        p[0] = s[3 * x + 2], p[1] = s[3 * x + 1], p[2] = s[3 * x], p[3] = 255;
      else if (bgra) {
        const uint8_t *q = s + 4 * x;
        p[0] = q[2], p[1] = q[1], p[2] = q[0], p[3] = !comp || m[3] ? q[3] : 255;
        alpha |= p[3];
      } else {
        uint32_t v = bpp == 16 ? le16(s + 2 * x) : le32(s + 4 * x);
        for (int i = 0; i < 4; i++)
          p[i] = masked(v, shifts[i], maxima[i]);
      }
    }
  }
  // In 32-bit BI_RGB, an all-zero padding byte denotes an opaque image.
  if (bpp == 32 && !comp && !alpha)
    for (size_t i = 3; i < (size_t)w * h * 4; i += 4)
      o->p[i] = 255;
  return 0;
}
static int bmp_layout(int w, int h, int alpha, size_t *stride, size_t *size) {
  if (!img_size_ok(w, h))
    return -1;
  uint64_t row = ((uint64_t)w * (alpha ? 32 : 24) + 31) / 32 * 4, raster = row * h;
  if (raster > UINT32_MAX - (alpha ? 122u : 54u) || raster > SIZE_MAX)
    return -1;
  *stride = (size_t)row, *size = (size_t)raster;
  return 0;
}
int bmp_enc(const img *im, buf *o) {
  if (!img_size_ok(im->w, im->h))
    return -1;
  int a = img_channels(im) % 2 == 0, bpp = a ? 32 : 24, hs = a ? 108 : 40;
  size_t stride, size;
  if (bmp_layout(im->w, im->h, a, &stride, &size))
    return -1;
  buf_put(o, "BM", 2), put32(o, (uint32_t)(14 + hs + size)), put32(o, 0), put32(o, 14u + hs);
  put32(o, (uint32_t)hs), put32(o, (uint32_t)im->w), put32(o, (uint32_t)im->h), put16(o, 1), put16(o, (unsigned)bpp);
  put32(o, a ? 3 : 0), put32(o, (uint32_t)size), put32(o, 2835), put32(o, 2835), put32(o, 0), put32(o, 0);
  if (a) {
    put32(o, 0xff0000), put32(o, 0xff00), put32(o, 0xff), put32(o, 0xff000000u), put32(o, 0x73524742); // 'sRGB'
    memset(buf_room(o, 48), 0, 48), o->n += 48;
  }
  for (int y = im->h - 1; y >= 0; y--) {
    uint8_t *d = buf_room(o, stride);
    const uint8_t *s = im->p + (size_t)y * im->w * 4;
    memset(d, 0, stride);
    for (int x = 0; x < im->w; x++, s += 4, d += bpp / 8) {
      d[0] = s[2], d[1] = s[1], d[2] = s[0];
      if (a)
        d[3] = s[3];
    }
    o->n += stride;
  }
  return 0;
}

// PNM reads P1 through P7 with any legal maxval and writes P4 through P7.
typedef struct {
  const uint8_t *p, *e;
} cur;
static void comment(cur *c) {
  while (c->p < c->e && *c->p != '\n' && *c->p != '\r')
    c->p++;
}
static int token(cur *c, char *t, int cap) {
  for (;;) {
    while (c->p < c->e && isspace(*c->p))
      c->p++;
    if (c->p < c->e && *c->p == '#') {
      comment(c);
      continue;
    }
    break;
  }
  int n = 0;
  while (c->p < c->e && !isspace(*c->p) && *c->p != '#' && n < cap - 1)
    t[n++] = (char)*c->p++;
  t[n] = 0;
  return n;
}
static int number(cur *c) {
  char t[24], *end;
  int n = token(c, t, sizeof t);
  if (!n || memchr(t, 0, (size_t)n) || (c->p < c->e && !isspace(*c->p) && *c->p != '#'))
    return -1;
  errno = 0;
  long v = strtol(t, &end, 10);
  return errno || *end || v < 0 || v > INT_MAX ? -1 : (int)v;
}
static int pam_header(cur *c, int *w, int *h, int *ch, int *max) {
  if (c->p < c->e && *c->p == '\r')
    c->p++;
  if (c->p == c->e || *c->p++ != '\n')
    return -1;
  static const char *const names[] = {"WIDTH", "HEIGHT", "DEPTH", "MAXVAL"};
  int *fields[] = {w, h, ch, max};
  unsigned seen = 0;
  while (c->p < c->e) {
    const uint8_t *end = memchr(c->p, '\n', (size_t)(c->e - c->p));
    if (!end)
      return -1;
    cur line = {c->p, end};
    c->p = end + 1;
    while (line.p < line.e && isspace(*line.p))
      line.p++;
    if (line.p == line.e || *line.p == '#')
      continue;
    if (memchr(line.p, 0, (size_t)(line.e - line.p)))
      return -1;
    char key[9], extra[2];
    token(&line, key, sizeof key);
    if (line.p < line.e && !isspace(*line.p) && *line.p != '#')
      return -1;
    if (!strcmp(key, "TUPLTYPE"))
      continue;
    if (!strcmp(key, "ENDHDR"))
      return seen == 15 && !token(&line, extra, sizeof extra) ? 0 : -1;
    int i = 0;
    while (i < 4 && strcmp(key, names[i]))
      i++;
    if (i == 4 || (seen & (1u << i)))
      return -1;
    *fields[i] = number(&line);
    if (*fields[i] < 1 || token(&line, extra, sizeof extra))
      return -1;
    seen |= 1u << i;
  }
  return -1;
}
int pnm_dec(const uint8_t *d, size_t n, img *o) {
  if (n < 3 || d[0] != 'P' || d[1] < '1' || d[1] > '7' || !isspace(d[2]))
    return -1;
  cur c = {d + 2, d + n};
  int k = d[1] - '0', w = -1, h = -1, ch = k == 3 || k == 6 ? 3 : 1, max = 1;
  if (k == 7) {
    if (pam_header(&c, &w, &h, &ch, &max))
      return -1;
  } else {
    w = number(&c), h = number(&c);
    if (k != 1 && k != 4)
      max = number(&c);
  }
  if (ch < 1 || ch > 4 || max < 1 || max > 65535 || !img_size_ok(w, h))
    return -1;
  int cr_separator = 0;
  if (k != 7) {
    if (c.p < c.e && *c.p == '#')
      comment(&c);
    if (c.p == c.e || !isspace(*c.p))
      return -1;
    cr_separator = *c.p++ == '\r';
  }
  int wide = max > 255;
  size_t np = (size_t)w * h, row = (size_t)(w + 7) / 8, available = (size_t)(c.e - c.p);
  size_t stride = (size_t)ch * (k >= 5 ? wide + 1 : 1);
  // Require an exact raster size before consuming an LF that could be the first pixel byte.
  if (k >= 4 && cr_separator && available && *c.p == '\n') {
    size_t unit = k == 4 ? row : stride, count = k == 4 ? (size_t)h : np;
    if ((available - 1) % unit == 0 && (available - 1) / unit == count)
      c.p++, available--;
  }
  // Even plain PNM needs at least one byte per sample.
  if ((k == 4 ? (size_t)h > available / row : np > available / stride) || img_alloc(o, w, h))
    return -1;
  if (k >= 5 && max == 255) {
    unpack_pixels(o->p, c.p, np, ch);
    return 0;
  }
  for (size_t i = 0; i < np; i++) {
    unsigned v[4] = {0, 0, 0, 0};
    for (int j = 0; j < ch; j++)
      if (k == 4)
        v[j] = !((c.p[(i / w) * row + (i % w) / 8] >> (7 - i % w % 8)) & 1);
      else if (k >= 5)
        v[j] = wide ? (unsigned)c.p[0] << 8 | c.p[1] : c.p[0], c.p += 1 + wide;
      else if (k == 1) { // Plain PBM digits may be adjacent.
        char t[2];
        if (!token(&c, t, 2) || (t[0] != '0' && t[0] != '1'))
          goto bad_pnm;
        v[j] = t[0] == '0';
      } else {
        int x = number(&c);
        if (x < 0)
          goto bad_pnm;
        v[j] = (unsigned)x;
      }
    for (int j = 0; j < ch; j++)
      if (v[j] > (unsigned)max)
        goto bad_pnm;
    uint8_t *p = o->p + 4 * i;
    if (max != 255)
      for (int j = 0; j < ch; j++)
        v[j] = (v[j] * 255 + (unsigned)max / 2) / (unsigned)max;
    p[0] = (uint8_t)v[0], p[1] = (uint8_t)(ch >= 3 ? v[1] : v[0]), p[2] = (uint8_t)(ch >= 3 ? v[2] : v[0]);
    p[3] = ch == 2 ? (uint8_t)v[1] : ch == 4 ? (uint8_t)v[3] : 255;
  }
  return 0;
bad_pnm:
  free(o->p);
  return -1;
}
int pnm_enc(const img *im, int fmt, buf *o) {
  if (!img_size_ok(im->w, im->h))
    return -1;
  int nc = fmt == PBM || fmt == PGM ? 1 : fmt == PPM ? 3 : 4;
  char h[96];
  int hn = fmt == PAM
               ? snprintf(h, sizeof h, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n",
                          im->w, im->h)
           : fmt == PBM ? snprintf(h, sizeof h, "P4\n%d %d\n", im->w, im->h)
                        : snprintf(h, sizeof h, "P%d\n%d %d\n255\n", nc == 1 ? 5 : 6, im->w, im->h);
  size_t rb = fmt == PBM ? ((size_t)im->w + 7) / 8 : (size_t)im->w * nc;
  if (hn < 0 || (size_t)hn >= sizeof h || (size_t)hn > SIZE_MAX - o->n ||
      (size_t)im->h > (SIZE_MAX - o->n - (size_t)hn) / rb)
    return -1;
  size_t raster = (size_t)im->h * rb;
  uint8_t *d = buf_try_room(o, (size_t)hn + raster);
  if (!d)
    return -1;
  memcpy(d, h, (size_t)hn);
  d += hn;
  o->n += (size_t)hn + raster;
  if (nc == 4) {
    memcpy(d, im->p, raster);
    return 0;
  }
  for (int y = 0; y < im->h; y++, d += rb) {
    const uint8_t *s = im->p + (size_t)y * im->w * 4;
    if (fmt == PBM) {
      memset(d, 0, rb);
      for (int x = 0; x < im->w; x++, s += 4)
        if (im_luma(s) < 128)
          d[x / 8] |= (uint8_t)(0x80 >> (x % 8));
    } else if (nc == 1)
      for (int x = 0; x < im->w; x++, s += 4)
        d[x] = im_luma(s);
    else
      pack_row(d, s, im->w, nc);
  }
  return 0;
}

enum { QOI_RGB = 0x00ffffffu };

static unsigned qoi_hash(uint32_t px) {
  uint32_t rb = px & 0x00ff00ffu, ga = (px >> 8) & 0x00ff00ffu;
  // Each product accumulates its two channel weights in the high half.
  return ((rb * 0x00030007u + ga * 0x0005000bu) >> 16) & 63;
}

static void qoi_store(uint8_t *d, uint32_t px) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  memcpy(d, &px, 4);
#else
  d[0] = (uint8_t)px;
  d[1] = (uint8_t)(px >> 8);
  d[2] = (uint8_t)(px >> 16);
  d[3] = (uint8_t)(px >> 24);
#endif
}

static uint32_t qoi_add(uint32_t px, int r, int g, int b) {
  return (px & ~QOI_RGB) | ((px + (uint32_t)r) & 255u) | ((px + ((uint32_t)g << 8)) & 0xff00u) |
         ((px + ((uint32_t)b << 16)) & 0xff0000u);
}

int qoi_dec(const uint8_t *d, size_t n, img *o) {
  if (n < 22 || memcmp(d, "qoif", 4) || (d[12] != 3 && d[12] != 4) || d[13] > 1 ||
      memcmp(d + n - 8, "\0\0\0\0\0\0\0\1", 8))
    return -1;
  int w = (int)((uint32_t)d[4] << 24 | d[5] << 16 | d[6] << 8 | d[7]),
      h = (int)((uint32_t)d[8] << 24 | d[9] << 16 | d[10] << 8 | d[11]);
  if (!img_size_ok(w, h) || ((uint64_t)w * h + 61) / 62 > n - 22 || img_alloc(o, w, h))
    return -1;
  uint32_t index[64] = {0}, px = 0xff000000u;
  const uint8_t *s = d + 14, *end = d + n - 8;
  uint8_t *out = o->p;
  size_t remaining = (size_t)w * h;
  // A leading run inserts the initial opaque black pixel into the empty index.
  if (s != end && *s >= 0xc0 && *s < 0xfe)
    index[qoi_hash(px)] = px;
  while (remaining) {
    if (s == end)
      goto invalid;
    unsigned b = *s++;
    if (b == 0xff) {
      if (end - s < 4)
        goto invalid;
      px = le32(s);
      s += 4;
    } else if (b == 0xfe) {
      if (end - s < 3)
        goto invalid;
      // The validated end marker also makes the fourth byte readable.
      px = (px & ~QOI_RGB) | (le32(s) & QOI_RGB);
      s += 3;
    } else {
      switch (b >> 6) {
      case 0:
        px = index[b];
        break;
      case 1:
        px = qoi_add(px, (int)(b >> 4 & 3) - 2, (int)(b >> 2 & 3) - 2, (int)(b & 3) - 2);
        break;
      case 2: {
        if (s == end)
          goto invalid;
        int dg = (int)(b & 63) - 32, x = *s++;
        px = qoi_add(px, dg - 8 + (x >> 4), dg, dg - 8 + (x & 15));
        break;
      }
      default: {
        size_t run = (b & 63) + 1;
        if (run > remaining)
          goto invalid;
        remaining -= run;
        do {
          qoi_store(out, px);
          out += 4;
        } while (--run);
        continue;
      }
      }
    }
    index[qoi_hash(px)] = px;
    qoi_store(out, px);
    out += 4;
    remaining--;
  }
  if (s == end)
    return 0;
invalid:
  free(o->p);
  return -1;
}

static uint8_t *qoi_room(buf *o, size_t count, size_t left, size_t trailing) {
  size_t need = count * 5 + trailing;
  if (o->cap - o->n >= need)
    return o->p + o->n;
  size_t limit = o->n + left * 5 + trailing;
  if (limit - o->cap >= o->cap)
    return buf_try_room(o, need);
  // The remaining pixels cannot use an entire doubling of the buffer.
  uint8_t *p = realloc(o->p, limit);
  if (!p)
    return NULL;
  o->p = p;
  o->cap = limit;
  return p + o->n;
}

int qoi_enc(const img *im, buf *o) {
  if (!img_size_ok(im->w, im->h))
    return -1;
  size_t np = (size_t)im->w * im->h, begin = o->n;
  if (begin > SIZE_MAX - 22 || np > (SIZE_MAX - begin - 22) / 5)
    return -1;

  enum { QOI_CHUNK = 1024 };
  size_t first = (np < QOI_CHUNK ? np : QOI_CHUNK) * 5;
  // Every QOI opcode represents at most 62 pixels.
  size_t minimum = (np + 61) / 62;
  uint8_t *header = buf_try_room(o, 22 + (first > minimum ? first : minimum));
  if (!header)
    return -1;
  memcpy(header, "qoif", 4);
  for (int i = 0; i < 4; i++) {
    header[4 + i] = (uint8_t)(im->w >> (24 - 8 * i));
    header[8 + i] = (uint8_t)(im->h >> (24 - 8 * i));
  }
  header[13] = 0;
  o->n += 14;

  uint32_t index[64] = {0}, prev = 0xff000000u, alpha = 255;
  unsigned run = 0;
  const uint8_t *p = im->p;
  size_t remaining = np;
  while (remaining) {
    size_t wanted = remaining < QOI_CHUNK ? remaining : QOI_CHUNK;
    size_t trailing = 8 + !!run;
    uint8_t *start = qoi_room(o, wanted, remaining, trailing);
    if (!start) {
      o->n = begin;
      return -1;
    }
    size_t count = (o->cap - o->n - trailing) / 5;
    if (count > remaining)
      count = remaining;
    remaining -= count;
    const uint8_t *end = p + count * 4;
    uint8_t *d = start;
    for (; p != end; p += 4) {
      uint32_t px = le32(p);
      if (px == prev) {
        if (++run == 62)
          *d++ = (uint8_t)(0xc0 | (run - 1)), run = 0;
        continue;
      }
      if (run)
        *d++ = (uint8_t)(0xc0 | (run - 1)), run = 0;
      alpha &= px >> 24;
      unsigned slot = qoi_hash(px);
      if (index[slot] == px)
        *d++ = (uint8_t)slot;
      else {
        index[slot] = px;
        if ((px ^ prev) <= QOI_RGB) {
          int dr = (int8_t)(px - prev), dg = (int8_t)((px >> 8) - (prev >> 8)),
              db = (int8_t)((px >> 16) - (prev >> 16)), rg = dr - dg, bg = db - dg;
          if ((unsigned)(dr + 2) < 4 && (unsigned)(dg + 2) < 4 && (unsigned)(db + 2) < 4)
            *d++ = (uint8_t)(0x40 | (dr + 2) << 4 | (dg + 2) << 2 | (db + 2));
          else if ((unsigned)(rg + 8) < 16 && (unsigned)(dg + 32) < 64 && (unsigned)(bg + 8) < 16)
            *d++ = (uint8_t)(0x80 | (dg + 32)), *d++ = (uint8_t)((rg + 8) << 4 | (bg + 8));
          else {
            *d++ = 0xfe;
            qoi_store(d, px);
            d += 3;
          }
        } else {
          *d++ = 0xff;
          qoi_store(d, px);
          d += 4;
        }
      }
      prev = px;
    }
    o->n += (size_t)(d - start);
  }
  o->p[begin + 12] = alpha == 255 ? 3 : 4;
  if (run)
    o->p[o->n++] = (uint8_t)(0xc0 | (run - 1));
  memcpy(o->p + o->n, "\0\0\0\0\0\0\0\1", 8);
  o->n += 8;
  return 0;
}

// TGA reads indexed, truecolor, and grayscale images and writes RLE truecolor.
int tga_dec(const uint8_t *d, size_t n, img *o) {
  if (n < 18)
    return -1;
  int idl = d[0], cmt = d[1], type = d[2], cmf = (int)le16(d + 3), cml = (int)le16(d + 5), cmd = d[7];
  int w = (int)le16(d + 12), h = (int)le16(d + 14), bpp = d[16], desc = d[17], rle = type & 8;
  type &= ~8;
  int cb = (cmd + 7) / 8, pb = (bpp + 7) / 8;
  if (cmt > 1 || (desc & 0xc0) || (type != 1 && type != 2 && type != 3) ||
      (type == 1 && (!cmt || !cml || (bpp != 8 && bpp != 15 && bpp != 16))) ||
      (type == 2 && bpp != 15 && bpp != 16 && bpp != 24 && bpp != 32) || (type == 3 && bpp != 8 && bpp != 16))
    return -1;
  size_t off = 18u + idl + (cmt ? (size_t)cb * cml : 0);
  if (off > n || (cmt && cmd != 15 && cmd != 16 && cmd != 24 && cmd != 32) || !img_size_ok(w, h))
    return -1;
  int alpha = (desc & 15) || (type == 1 && cmd == 32), premultiplied = 0;
  if (n >= 26 && !memcmp(d + n - 18, "TRUEVISION-XFILE.", 18)) {
    n -= 26;
    uint32_t ext = le32(d + n), developer = le32(d + n + 4);
    if (ext) {
      if (ext < off || ext > n || n - ext < 495)
        return -1;
      unsigned size = le16(d + ext);
      if (size < 495 || size > n - ext)
        return -1;
      int attr = d[ext + 494];
      if (attr <= 4)
        alpha = attr >= 2, premultiplied = attr == 4;
      n = ext;
    }
    if (developer && developer < n)
      n = developer;
    if (off > n)
      return -1;
  }
  size_t np = (size_t)w * h;
  if ((!rle && np > (n - off) / (size_t)pb) || (rle && (np + 127) / 128 > (n - off) / (size_t)(pb + 1)) ||
      img_alloc(o, w, h))
    return -1;
  const uint8_t *pal = d + 18 + idl, *s = d + off, *e = d + n;
  int left = desc & 16 ? w - 1 : 0, dx = desc & 16 ? -1 : 1;
  int y = desc & 32 ? 0 : h - 1, dy = desc & 32 ? 1 : -1;
  int x = left, bits = type == 1 ? cmd : bpp;
  for (size_t i = 0; i < np;) {
    int count = 1, raw = 1;
    if (rle) {
      if (s >= e)
        goto bad;
      count = (*s & 127) + 1, raw = !(*s++ & 128);
    }
    if ((size_t)count > np - i || (size_t)(e - s) < (size_t)pb * (raw ? count : 1))
      goto bad;
    for (int k = 0; k < count; k++, i++) {
      const uint8_t *q = s;
      if (raw || k == count - 1)
        s += pb;
      uint8_t *p = o->p + ((size_t)y * w + x) * 4;
      x += dx;
      if (x < 0 || x == w)
        x = left, y += dy;
      if (type == 1) {
        int ix = (pb == 1 ? *q : (int)le16(q)) - cmf;
        if (ix < 0 || ix >= cml)
          goto bad;
        q = pal + ix * cb;
      }
      if (type == 3)
        p[0] = p[1] = p[2] = *q, p[3] = bpp == 16 && alpha ? q[1] : 255;
      else if (bits <= 16) {
        unsigned v = le16(q);
        p[0] = (uint8_t)((v >> 10 & 31) * 255 / 31), p[1] = (uint8_t)((v >> 5 & 31) * 255 / 31),
        p[2] = (uint8_t)((v & 31) * 255 / 31), p[3] = bits == 16 && alpha && !(v & 0x8000) ? 0 : 255;
      } else
        p[0] = q[2], p[1] = q[1], p[2] = q[0], p[3] = bits == 32 && alpha ? q[3] : 255;
    }
  }
  if (premultiplied)
    im_unpremultiply(o);
  return 0;
bad:
  free(o->p);
  return -1;
}
int tga_enc(const img *im, buf *o) {
  if (!img_size_ok(im->w, im->h) || im->w > 65535 || im->h > 65535)
    return -1;
  int a = img_channels(im) % 2 == 0, pb = a ? 4 : 3;
  uint8_t hdr[18] = {0, 0, 10};
  hdr[12] = (uint8_t)im->w, hdr[13] = (uint8_t)(im->w >> 8), hdr[14] = (uint8_t)im->h, hdr[15] = (uint8_t)(im->h >> 8);
  hdr[16] = (uint8_t)(pb * 8), hdr[17] = (uint8_t)(32 | (a ? 8 : 0));
  buf_put(o, hdr, 18);
  const uint32_t *p = (const uint32_t *)im->p;
  for (int y = 0; y < im->h; y++) {
    const uint32_t *r = p + (size_t)y * im->w;
    uint8_t *d = buf_room(o, (size_t)im->w * (pb + 1)), *d0 = d;
    for (int x = 0; x < im->w;) { // Keep packets within one row.
      int run = 1;
      while (x + run < im->w && run < 128 && r[x + run] == r[x])
        run++;
      int lit = run > 1 ? 0 : 1;
      if (lit)
        while (x + lit < im->w && lit < 128 && (x + lit + 1 >= im->w || r[x + lit] != r[x + lit + 1]))
          lit++;
      *d++ = (uint8_t)(lit ? lit - 1 : 128 | (run - 1));
      for (int k = 0; k < (lit ? lit : 1); k++) {
        const uint8_t *s = (const uint8_t *)(r + x + k);
        *d++ = s[2], *d++ = s[1], *d++ = s[0];
        if (a)
          *d++ = s[3];
      }
      x += lit ? lit : run;
    }
    o->n += (size_t)(d - d0);
  }
  buf_put(o, "\0\0\0\0\0\0\0\0TRUEVISION-XFILE.", 26);
  return 0;
}

// GIF decodes the first frame and rejects incomplete sub-blocks or LZW data.
int gif_dec(const uint8_t *d, size_t n, img *o) {
  if (n < 13 || (memcmp(d, "GIF87a", 6) && memcmp(d, "GIF89a", 6)))
    return -1;
  int sw = (int)le16(d + 6), sh = (int)le16(d + 8), trans = -1;
  size_t at = 13, gsize = d[10] & 128 ? (size_t)3 << ((d[10] & 7) + 1) : 0;
  if (!img_size_ok(sw, sh) || gsize > n - at)
    return -1;
  const uint8_t *gct = d + at;
  at += gsize;
  while (at < n && d[at] == 0x21) {
    if (n - at < 2)
      return -1;
    int label = d[at + 1];
    at += 2;
    if (label == 0xf9) {
      if (n - at < 6 || d[at] != 4 || d[at + 5])
        return -1;
      trans = d[at + 1] & 1 ? d[at + 4] : -1;
    }
    for (;;) {
      if (at == n)
        return -1;
      size_t len = d[at++];
      if (len > n - at)
        return -1;
      at += len;
      if (!len)
        break;
    }
    if (label == 1)
      trans = -1; // The plain text extension consumes the graphic control block.
  }
  if (n - at < 10 || d[at] != 0x2c)
    return -1;
  const uint8_t *p = d + at;
  int x0 = (int)le16(p + 1), y0 = (int)le16(p + 3), w = (int)le16(p + 5), h = (int)le16(p + 7), fl = p[9];
  at += 10;
  int pn = 2 << (fl & 128 ? fl & 7 : d[10] & 7);
  size_t psize = fl & 128 ? (size_t)pn * 3 : 0;
  if (!w || !h || x0 + w > sw || y0 + h > sh || psize > n - at || (!(fl & 128) && !gsize))
    return -1;
  const uint8_t *pal = fl & 128 ? d + at : gct;
  at += psize;
  if (at == n || d[at] < 2 || d[at] > 8)
    return -1;
  int mcs = d[at++], clear = 1 << mcs, size = mcs + 1, next = clear + 2, old = -1, first = 0;
  size_t np = (size_t)w * h, k = 0;
  // Each LZW code takes at least three bits and expands to at most 4096 pixels.
  if (((uint64_t)np * 3 + 32767) / 32768 > n - at)
    return -1;
  uint16_t pre[4096];
  uint8_t suf[4096], stk[4096], *ix = malloc(np);
  if (!ix)
    return -1;
  uint32_t acc = 0;
  int nb = 0, ended = 0, cleared = 0;
  for (int i = 0; i < clear; i++)
    suf[i] = (uint8_t)i;
  for (;;) {
    if (at == n)
      goto bad;
    size_t len = d[at++];
    if (len > n - at)
      goto bad;
    if (!len)
      break;
    for (size_t j = 0; j < len; j++) {
      if (ended)
        continue;
      acc |= (uint32_t)d[at + j] << nb, nb += 8;
      while (nb >= size && !ended) {
        int code = (int)(acc & ((1u << size) - 1)), in = code, sp = 0;
        acc >>= size, nb -= size;
        if (code == clear) {
          size = mcs + 1, next = clear + 2, old = -1, cleared = 1;
          continue;
        }
        if (!cleared)
          goto bad;
        if (code == clear + 1) {
          ended = 1;
          break;
        }
        if (code > next || (old < 0 && code >= clear))
          goto bad;
        if (code == next)
          stk[sp++] = (uint8_t)first, code = old;
        while (code >= clear) {
          if (code < clear + 2 || code >= next || sp >= 4095)
            goto bad;
          stk[sp++] = suf[code], code = pre[code];
        }
        stk[sp++] = (uint8_t)(first = code);
        if ((size_t)sp > np - k)
          goto bad;
        while (sp)
          ix[k++] = stk[--sp];
        if (old >= 0 && next < 4096) {
          pre[next] = (uint16_t)old, suf[next] = (uint8_t)first;
          if (++next == 1 << size && size < 12)
            size++;
        }
        old = in;
      }
    }
    at += len;
  }
  if (!ended || k != np || img_alloc(o, sw, sh))
    goto bad;
  uint8_t bg[4] = {0};
  if (trans < 0 && gsize && (size_t)d[11] * 3 < gsize) {
    memcpy(bg, gct + (size_t)d[11] * 3, 3);
    bg[3] = 255;
  }
  if (w != sw || h != sh)
    for (size_t i = 0; i < (size_t)sw * sh; i++)
      memcpy(o->p + i * 4, bg, 4);
  for (int r = 0, pass = 0, y = 0; r < h; r++) {
    static const int start[4] = {0, 4, 2, 1}, step[4] = {8, 8, 4, 2};
    if (fl & 64) {
      while (y >= h && pass < 3)
        y = start[++pass];
    } else
      y = r;
    for (int x = 0; x < w; x++) {
      int c = ix[(size_t)r * w + x];
      if (c >= pn) {
        free(o->p);
        *o = (img){0};
        goto bad;
      }
      uint8_t *q = o->p + ((size_t)(y0 + y) * sw + x0 + x) * 4;
      q[0] = pal[3 * c], q[1] = pal[3 * c + 1], q[2] = pal[3 * c + 2], q[3] = c == trans ? 0 : 255;
    }
    if (fl & 64)
      y += step[pass];
  }
  free(ix);
  return 0;
bad:
  free(ix);
  return -1;
}
