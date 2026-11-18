#include "im.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)be16(p) << 16 | be16(p + 2); }
static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void put_be16(buf *b, unsigned x) { buf_put(b, (uint8_t[]){(uint8_t)(x >> 8), (uint8_t)x}, 2); }
static void put_be32(buf *b, uint32_t x) { put_be16(b, x >> 16), put_be16(b, x); }
static void put_le32(buf *b, uint32_t x) {
  buf_put(b, (uint8_t[]){(uint8_t)x, (uint8_t)(x >> 8), (uint8_t)(x >> 16), (uint8_t)(x >> 24)}, 4);
}

static int ico_entry_dec(const uint8_t *p, size_t len, int w, int h, img *o) {
  if (len >= 24 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8)) {
    if (be32(p + 16) != (unsigned)w || be32(p + 20) != (unsigned)h || png_dec(p, len, o))
      return -1;
    return o->w == w && o->h == h ? 0 : -1;
  }
  if (len < 40 || le32(p + 4) != (unsigned)w || le32(p + 8) != (unsigned)h * 2 || p[12] != 1 || p[13])
    return -1;
  uint32_t header = le32(p), compression = le32(p + 16);
  unsigned bpp = p[14] | (unsigned)p[15] << 8;
  if (header < 40 || header > len || compression ||
      (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32))
    return -1;
  unsigned colors = bpp <= 8 ? 1u << bpp : 0;
  uint32_t used = le32(p + 32);
  if (colors && used) {
    if (used > colors)
      return -1;
    colors = used;
  }
  const uint8_t *palette = p + header;
  size_t offset = (size_t)header + 4u * colors;
  size_t row = ((size_t)w * bpp + 31) / 32 * 4, maskrow = ((size_t)w + 31) / 32 * 4;
  if (4u * colors > len - header || row * h > len - offset)
    return -1;
  size_t mask_offset = offset + row * h;
  int has_mask = maskrow * h <= len - mask_offset;
  if ((!has_mask && (bpp != 32 || mask_offset != len)) || img_alloc(o, w, h))
    return -1;
  int has_alpha = 0;
  for (int y = 0; y < h; y++) {
    const uint8_t *src = p + offset + row * (size_t)(h - 1 - y);
    uint8_t *px = o->p + (size_t)y * w * 4;
    for (int x = 0; x < w; x++, px += 4) {
      if (bpp <= 8) {
        unsigned bit = x * bpp;
        unsigned index = (src[bit / 8] >> (8 - bpp - bit % 8)) & ((1u << bpp) - 1);
        if (index >= colors)
          return -1;
        const uint8_t *color = palette + 4u * index;
        px[0] = color[2], px[1] = color[1], px[2] = color[0];
      } else if (bpp == 16) {
        unsigned color = src[2 * x] | (unsigned)src[2 * x + 1] << 8;
        for (int c = 0; c < 3; c++)
          px[c] = (uint8_t)((((color >> (10 - 5 * c)) & 31) * 255 + 15) / 31);
      } else {
        const uint8_t *color = src + x * (bpp / 8);
        px[0] = color[2], px[1] = color[1], px[2] = color[0];
      }
      px[3] = bpp == 32 ? src[x * 4 + 3] : 255;
      if (bpp == 32)
        has_alpha |= px[3];
    }
  }
  if (!has_alpha)
    for (int y = 0; y < h; y++) {
      const uint8_t *mask = has_mask ? p + mask_offset + maskrow * (size_t)(h - 1 - y) : NULL;
      for (int x = 0; x < w; x++)
        o->p[((size_t)y * w + x) * 4 + 3] = mask && (mask[x / 8] & (128 >> (x % 8))) ? 0 : 255;
    }
  return 0;
}

typedef struct {
  size_t entry;
  unsigned area, depth;
} ico_candidate;

static int ico_compare(const void *a, const void *b) {
  const ico_candidate *x = a, *y = b;
  if (x->area != y->area)
    return x->area > y->area ? -1 : 1;
  if (x->depth != y->depth)
    return x->depth > y->depth ? -1 : 1;
  return x->entry < y->entry ? -1 : x->entry > y->entry;
}

int ico_dec(const uint8_t *d, size_t n, img *o) {
  if (n < 22 || memcmp(d, "\0\0\1\0", 4))
    return -1;
  unsigned count = (unsigned)d[4] | (unsigned)d[5] << 8;
  if (!count || count > (n - 6) / 16)
    return -1;
  ico_candidate *entries = malloc((size_t)count * sizeof *entries);
  if (!entries)
    return -1;
  unsigned valid = 0;
  for (unsigned i = 0; i < count; i++) {
    size_t p = 6 + (size_t)i * 16;
    unsigned w = d[p] ? d[p] : 256, h = d[p + 1] ? d[p + 1] : 256;
    uint32_t size = le32(d + p + 8), off = le32(d + p + 12);
    if (size >= 8 && off >= 6 + count * 16u && off <= n && size <= n - off) {
      unsigned depth = !memcmp(d + off, "\x89PNG\r\n\x1a\n", 8) ? 32
                       : size >= 40                             ? d[off + 14] | (unsigned)d[off + 15] << 8
                                                                : 0;
      entries[valid++] = (ico_candidate){p, w * h, depth};
    }
  }
  qsort(entries, valid, sizeof *entries, ico_compare);
  int result = -1;
  for (unsigned i = 0; i < valid; i++) {
    size_t p = entries[i].entry;
    int w = d[p] ? d[p] : 256, h = d[p + 1] ? d[p + 1] : 256;
    size_t off = le32(d + p + 12), len = le32(d + p + 8);
    if (!ico_entry_dec(d + off, len, w, h, o)) {
      result = 0;
      break;
    }
    free(o->p);
    o->p = NULL;
  }
  free(entries);
  return result;
}

int ico_enc(const img *im, buf *o) {
  if (!img_size_ok(im->w, im->h) || im->w > 256 || im->h > 256)
    return -1;
  buf png = {0};
  if (png_enc(im, -1, &png) || png.n > UINT32_MAX) {
    free(png.p);
    return -1;
  }
  buf_put(o, "\0\0\1\0\1\0", 6);
  buf_put(o, (uint8_t[]){(uint8_t)im->w, (uint8_t)im->h, 0, 0, 1, 0, 32, 0}, 8);
  put_le32(o, (uint32_t)png.n), put_le32(o, 22);
  buf_put(o, png.p, png.n);
  free(png.p);
  return 0;
}

static const struct {
  int size;
  char type[5];
} icns_sizes[] = {{16, "icp4"},  {32, "icp5"},   {64, "icp6"}, {128, "ic07"}, {256, "ic08"},
                  {512, "ic09"}, {1024, "ic10"}, {32, "ic11"}, {64, "ic12"},  {256, "ic13"},
                  {512, "ic14"}, {24, "sb24"},   {36, "icsB"}, {48, "SB24"}};

static const struct {
  int size;
  char type[5], alpha[5];
} icns_legacy[] = {{16, "ic04", ""},     {32, "ic05", ""},     {18, "icsb", ""},     {16, "is32", "s8mk"},
                   {32, "il32", "l8mk"}, {48, "ih32", "h8mk"}, {128, "it32", "t8mk"}};

static int icns_legacy_dec(const uint8_t *p, size_t n, const uint8_t *alpha, int size, int argb, img *o) {
  if (argb) {
    if (n < 4 || memcmp(p, "ARGB", 4))
      return -1;
    p += 4, n -= 4;
  } else if (size == 128) {
    if (n < 4 || be32(p))
      return -1;
    p += 4, n -= 4;
  }
  img out = {0};
  if (img_alloc(&out, size, size))
    return -1;
  size_t pixels = (size_t)size * size;
  if (!argb && n == pixels * 3) {
    for (size_t i = 0; i < pixels; i++)
      memcpy(out.p + 4 * i, p + 3 * i, 3);
  } else {
    size_t pos = 0;
    for (int plane = 0; plane < 3 + argb; plane++)
      for (size_t i = 0; i < pixels;) {
        if (pos == n)
          goto fail;
        unsigned control = p[pos++];
        int component = (plane + 3 * argb) % 4;
        size_t count = control < 128 ? control + 1 : control - 125;
        if (count > pixels - i || (control < 128 ? count : 1) > n - pos)
          goto fail;
        if (control < 128)
          for (size_t j = 0; j < count; j++)
            out.p[4 * i++ + component] = p[pos++];
        else {
          uint8_t value = p[pos++];
          for (size_t j = 0; j < count; j++)
            out.p[4 * i++ + component] = value;
        }
      }
    if (pos != n)
      goto fail;
  }
  if (!argb)
    for (size_t i = 0; i < pixels; i++)
      out.p[4 * i + 3] = alpha ? alpha[i] : 255;
  *o = out;
  return 0;
fail:
  free(out.p);
  return -1;
}

int icns_dec(const uint8_t *d, size_t n, img *o) {
  if (n < 8 || memcmp(d, "icns", 4) || be32(d + 4) != n)
    return -1;
  size_t offsets[sizeof icns_sizes / sizeof *icns_sizes] = {0};
  size_t legacy[sizeof icns_legacy / sizeof *icns_legacy] = {0};
  const uint8_t *masks[sizeof icns_legacy / sizeof *icns_legacy] = {0};
  for (size_t p = 8; p < n;) {
    if (n - p < 8)
      return -1;
    uint32_t chunk = be32(d + p + 4);
    if (chunk < 8 || chunk > n - p)
      return -1;
    if (chunk >= 32 && !memcmp(d + p + 8, "\x89PNG\r\n\x1a\n", 8))
      for (size_t i = 0; i < sizeof icns_sizes / sizeof *icns_sizes; i++) {
        unsigned size = (unsigned)icns_sizes[i].size;
        if (!offsets[i] && !memcmp(d + p, icns_sizes[i].type, 4) && be32(d + p + 24) == size &&
            be32(d + p + 28) == size)
          offsets[i] = p;
      }
    for (size_t i = 0; i < sizeof icns_legacy / sizeof *icns_legacy; i++) {
      size_t size = (size_t)icns_legacy[i].size;
      if (chunk > 8 && !legacy[i] && !memcmp(d + p, icns_legacy[i].type, 4))
        legacy[i] = p;
      if (icns_legacy[i].alpha[0] && chunk == 8 + size * size && !memcmp(d + p, icns_legacy[i].alpha, 4))
        masks[i] = d + p + 8;
    }
    p += chunk;
  }
  for (;;) {
    size_t best = 0;
    int size = 0;
    for (size_t i = 0; i < sizeof icns_sizes / sizeof *icns_sizes; i++)
      if (offsets[i] && icns_sizes[i].size > size)
        best = i, size = icns_sizes[i].size;
    size_t legacy_best = 0;
    int legacy_size = 0;
    for (size_t i = 0; i < sizeof icns_legacy / sizeof *icns_legacy; i++)
      if (legacy[i] && icns_legacy[i].size > legacy_size)
        legacy_best = i, legacy_size = icns_legacy[i].size;
    if (legacy_size > size) {
      size_t p = legacy[legacy_best];
      if (!icns_legacy_dec(d + p + 8, be32(d + p + 4) - 8, masks[legacy_best], legacy_size,
                           !icns_legacy[legacy_best].alpha[0], o))
        return 0;
      legacy[legacy_best] = 0;
      continue;
    }
    if (!size)
      return -1;
    size_t p = offsets[best];
    if (!png_dec(d + p + 8, be32(d + p + 4) - 8, o))
      return 0;
    offsets[best] = 0;
  }
}

static int icns_argb_enc(const img *im, const char *type, buf *o) {
  size_t pixels = (size_t)im->w * im->h;
  unsigned length = (unsigned)(12 + 4 * (pixels + (pixels + 127) / 128));
  buf_put(o, "icns", 4), put_be32(o, length + 8);
  buf_put(o, type, 4), put_be32(o, length);
  buf_put(o, "ARGB", 4);
  for (int c = 0; c < 4; c++)
    for (size_t pos = 0; pos < pixels;) {
      size_t count = pixels - pos > 128 ? 128 : pixels - pos;
      uint8_t *dst = buf_room(o, count + 1);
      dst[0] = (uint8_t)(count - 1);
      for (size_t i = 0; i < count; i++)
        dst[i + 1] = im->p[4 * (pos + i) + (c + 3) % 4];
      o->n += count + 1;
      pos += count;
    }
  return 0;
}

int icns_enc(const img *im, buf *o) {
  if (im->w != im->h)
    return -1;
  if (im->w == 16 || im->w == 32)
    return icns_argb_enc(im, im->w == 16 ? "ic04" : "ic05", o);
  const char *type = NULL;
  switch (im->w) {
  case 64:
    type = "ic12";
    break;
  case 128:
    type = "ic07";
    break;
  case 256:
    type = "ic08";
    break;
  case 512:
    type = "ic09";
    break;
  case 1024:
    type = "ic10";
    break;
  }
  if (!type)
    return -1;
  buf png = {0};
  if (png_enc(im, -1, &png) || png.n > UINT32_MAX - 16) {
    free(png.p);
    return -1;
  }
  buf_put(o, "icns", 4), put_be32(o, (uint32_t)png.n + 16);
  buf_put(o, type, 4), put_be32(o, (uint32_t)png.n + 8);
  buf_put(o, png.p, png.n);
  free(png.p);
  return 0;
}

static int psd_unpack(const uint8_t *src, size_t n, uint8_t *dst, size_t size) {
  size_t pos = 0, out = 0;
  while (pos < n) {
    unsigned code = src[pos++];
    if (code == 128)
      continue;
    size_t count = code < 128 ? code + 1 : 257 - code;
    if (count > size - out || (code < 128 ? count : 1) > n - pos)
      return -1;
    if (code < 128) {
      memcpy(dst + out, src + pos, count);
      pos += count;
    } else
      memset(dst + out, src[pos++], count);
    out += count;
  }
  return out == size ? 0 : -1;
}

static unsigned psd_matte(unsigned color, unsigned alpha) {
  return alpha ? 255 - alpha + (color * alpha + 127) / 255 : color;
}

static unsigned psd_unmatte(unsigned color, unsigned alpha, unsigned max) {
  if (!alpha || alpha == max)
    return color;
  unsigned sum = color + alpha;
  return sum > max ? ((sum - max) * max + alpha / 2) / alpha : 0;
}

// A simple full-size raw layer can preserve the exact samples lost in the merged matte.
static int psd_raw_layer(const uint8_t *p, size_t n, int w, int h, int ch, const uint8_t **planes) {
  size_t pixels = (size_t)w * h, header = 48 + 6 * ch;
  if (n < header || (pixels + 2) != (n - header) / ch || (n - header) % ch || be16(p) != 0xffff || be32(p + 2) ||
      be32(p + 6) || be32(p + 10) != (unsigned)h || be32(p + 14) != (unsigned)w || be16(p + 18) != (unsigned)ch ||
      memcmp(p + 20 + 6 * ch, "8BIMnorm\xff\0\0\0\0\0\0\x0c", 16) || be32(p + header - 12) || be32(p + header - 8) ||
      be32(p + header - 4))
    return 0;
  for (int c = 0; c < ch; c++) {
    size_t desc = 20 + 6 * c, offset = header + (pixels + 2) * c;
    if (be16(p + desc) != (c == ch - 1 ? 0xffffu : (unsigned)c) || be32(p + desc + 2) != pixels + 2 || be16(p + offset))
      return 0;
    planes[c] = p + offset + 2;
  }
  return 1;
}

static int psd_layer_matches(const uint8_t *merged, size_t pixels, int colors, const uint8_t *const *planes) {
  const uint8_t *alpha = planes[colors];
  if (memcmp(merged + pixels * colors, alpha, pixels))
    return 0;
  int plain = 1;
  for (int c = 0; c < colors && plain; c++)
    plain = !memcmp(merged + pixels * c, planes[c], pixels);
  if (plain)
    return 1;
  for (int c = 0; c < colors; c++) {
    const uint8_t *src = merged + pixels * c, *layer = planes[c];
    unsigned different = 0;
    for (size_t i = 0; i < pixels; i++)
      different |= src[i] ^ psd_matte(layer[i], alpha[i]);
    if (different)
      return 0;
  }
  return 1;
}

static unsigned psd_layer_count(const uint8_t *p, size_t n, size_t layer_size, int depth) {
  unsigned count = layer_size >= 2 ? be16(p + 4) : 0;
  size_t pos = 4 + layer_size;
  if (n - pos >= 4 && memcmp(p + pos, "8BIM", 4) && memcmp(p + pos, "8B64", 4)) {
    uint32_t mask = be32(p + pos);
    pos += 4;
    if (mask > n - pos)
      return count;
    pos += mask;
  }
  while (n - pos >= 12 && (!memcmp(p + pos, "8BIM", 4) || !memcmp(p + pos, "8B64", 4))) {
    const uint8_t *tag = p + pos + 4;
    uint32_t len = be32(tag + 4);
    uint64_t padded = ((uint64_t)len + 3) & ~(uint64_t)3;
    pos += 12;
    if (padded > n - pos)
      break;
    if (!memcmp(tag, depth == 16 ? "Mt16" : "Mtrn", 4))
      return 0x8000;
    if (depth == 16 && len >= 2 && !memcmp(tag, "Lr16", 4))
      count = be16(p + pos);
    pos += (size_t)padded;
  }
  return count;
}

int psd_dec(const uint8_t *d, size_t n, img *o) {
  if (n < 40 || memcmp(d, "8BPS\0\1", 6) || memcmp(d + 6, "\0\0\0\0\0\0", 6))
    return -1;
  unsigned width = be32(d + 18), height = be32(d + 14);
  int ch = be16(d + 12), mode = be16(d + 24), depth = be16(d + 22);
  int color_channels = mode == 3 ? 3 : 1;
  if (!width || !height || width > 30000 || height > 30000 || (depth != 8 && depth != 16) || (mode != 1 && mode != 3) ||
      ch < color_channels || ch > 56)
    return -1;
  int w = (int)width, h = (int)height, sample = depth / 8;
  size_t p = 26;
  int alpha = ch > color_channels, matted = 0, raw_layer = 0;
  const uint8_t *layer[4];
  for (int i = 0; i < 3; i++) {
    if (n - p < 4)
      return -1;
    uint32_t len = be32(d + p);
    p += 4;
    if (len > n - p)
      return -1;
    if (i == 2 && alpha && len >= 4 && be32(d + p) <= len - 4) {
      size_t layer_size = be32(d + p);
      unsigned count = psd_layer_count(d + p, len, layer_size, depth);
      if (count && count < 0x8000)
        alpha = 0;
      matted = count >= 0x8000;
      if (depth == 8 && count == 0xffff && ch == color_channels + 1) {
        if (len - layer_size == 8 && !be32(d + p + 4 + layer_size))
          raw_layer = psd_raw_layer(d + p + 4, layer_size, w, h, ch, layer);
      }
    }
    p += len;
  }
  if (n - p < 2)
    return -1;
  unsigned compression = be16(d + p);
  p += 2;
  size_t row_bytes = (size_t)w * sample, rows = (size_t)h * ch;
  int keep = color_channels + alpha;
  size_t pos[4];
  const uint8_t *table = NULL;
  uint8_t *raster = NULL;
  int predicted = compression == 3;
  if (compression == 1) {
    if (rows > (n - p) / 2 || width * (uint64_t)height > 16000000)
      return -1;
    table = d + p;
    p += 2 * rows;
    size_t data = p, minimum = 2 * ((row_bytes + 127) / 128);
    for (int c = 0; c < ch; c++) {
      if (c < keep)
        pos[c] = data;
      for (int y = 0; y < h; y++) {
        size_t len = be16(table + 2 * ((size_t)c * h + y));
        if (len < minimum || len > n - data)
          return -1;
        data += len;
      }
    }
  } else if (compression == 2 || predicted) {
    if (rows > (128u * 1024 * 1024) / row_bytes)
      return -1;
    size_t size = rows * row_bytes;
    raster = malloc(size);
    if (!raster || im_zinflate(d + p, n - p, raster, size)) {
      free(raster);
      return -1;
    }
    d = raster, p = 0;
  } else if (compression || row_bytes > (n - p) / rows)
    return -1;
  raw_layer = raw_layer && !compression && psd_layer_matches(d + p, (size_t)w * h, color_channels, layer);
  if (!table)
    for (int c = 0; c < keep; c++)
      pos[c] = raw_layer ? (size_t)(layer[c] - d) : p + row_bytes * h * c;
  uint8_t *scan = table ? malloc(row_bytes * keep) : NULL;
  if ((table && !scan) || img_alloc(o, w, h)) {
    free(scan), free(raster);
    return -1;
  }
  unsigned max = depth == 16 ? 65535 : 255;
  for (int y = 0; y < h; y++) {
    const uint8_t *plane[4];
    for (int c = 0; c < keep; c++) {
      plane[c] = d + pos[c];
      if (table) {
        size_t len = be16(table + 2 * ((size_t)c * h + y));
        uint8_t *row = scan + row_bytes * c;
        if (psd_unpack(plane[c], len, row, row_bytes)) {
          free(scan), free(o->p);
          o->p = NULL;
          return -1;
        }
        pos[c] += len;
        plane[c] = row;
      } else
        pos[c] += row_bytes;
    }
    uint8_t *pixel = o->p + (size_t)y * w * 4;
    if (!predicted && (!matted || raw_layer)) {
      const uint8_t *r = plane[0], *g = plane[mode == 3], *b = plane[mode == 3 ? 2 : 0];
      const uint8_t *a = alpha ? plane[color_channels] : NULL;
      for (int x = 0; x < w; x++, pixel += 4) {
        size_t i = (size_t)x * sample;
        pixel[0] = r[i], pixel[1] = g[i], pixel[2] = b[i], pixel[3] = a ? a[i] : 255;
      }
      continue;
    }
    unsigned values[4] = {0};
    for (int x = 0; x < w; x++, pixel += 4) {
      for (int c = 0; c < keep; c++) {
        const uint8_t *src = plane[c] + x * sample;
        unsigned v = sample == 2 ? be16(src) : *src;
        values[c] = predicted ? (values[c] + v) & max : v;
      }
      unsigned a = alpha ? values[color_channels] : max;
      for (int c = 0; c < color_channels; c++) {
        unsigned v = matted ? psd_unmatte(values[c], a, max) : values[c];
        pixel[c] = (uint8_t)(v >> (depth - 8));
      }
      if (mode == 1)
        pixel[1] = pixel[2] = pixel[0];
      pixel[3] = (uint8_t)(a >> (depth - 8));
    }
  }
  free(scan), free(raster);
  return 0;
}

static void psd_write_plane(const img *im, size_t pixels, int component, int matted, buf *o) {
  uint8_t *dst = buf_room(o, pixels);
  for (size_t i = 0; i < pixels; i++) {
    const uint8_t *src = im->p + 4 * i;
    dst[i] = (uint8_t)(matted ? psd_matte(src[component], src[3]) : src[component]);
  }
  o->n += pixels;
}

int psd_enc(const img *im, buf *o) {
  if (!img_size_ok(im->w, im->h) || im->w > 30000 || im->h > 30000)
    return -1;
  int ch = img_channels(im), alpha = ch == 2 || ch == 4;
  size_t pixels = (size_t)im->w * im->h;
  uint64_t plane_data = (uint64_t)pixels * ch;
  uint64_t layers = alpha ? 48 + 8 * ch + plane_data : 0;
  uint64_t total = 40 + plane_data + (alpha ? layers + 8 : 0);
  if (total > UINT32_MAX || total > SIZE_MAX - o->n)
    return -1;
  buf_room(o, (size_t)total);
  buf_put(o, "8BPS\0\1\0\0\0\0\0\0", 12);
  put_be16(o, (unsigned)ch), put_be32(o, (uint32_t)im->h), put_be32(o, (uint32_t)im->w);
  put_be16(o, 8), put_be16(o, ch <= 2 ? 1 : 3);
  put_be32(o, 0), put_be32(o, 0);
  if (alpha) {
    // One layer with a negative count marks the first extra composite channel as transparency.
    put_be32(o, (uint32_t)layers + 8), put_be32(o, (uint32_t)layers), put_be16(o, 0xffff);
    put_be32(o, 0), put_be32(o, 0), put_be32(o, (uint32_t)im->h), put_be32(o, (uint32_t)im->w);
    put_be16(o, (unsigned)ch);
    for (int c = 0; c < ch; c++) {
      put_be16(o, c == ch - 1 ? 0xffffu : (unsigned)c);
      put_be32(o, (uint32_t)pixels + 2);
    }
    buf_put(o, "8BIMnorm\xff\0\0\0", 12);
    put_be32(o, 12);
    put_be32(o, 0), put_be32(o, 0), put_be32(o, 0);
    for (int c = 0; c < ch; c++) {
      put_be16(o, 0);
      psd_write_plane(im, pixels, c == ch - 1 ? 3 : c, 0, o);
    }
    put_be32(o, 0);
  } else
    put_be32(o, 0);
  put_be16(o, 0);
  for (int c = 0; c < ch; c++) {
    int transparency = alpha && c == ch - 1;
    psd_write_plane(im, pixels, transparency ? 3 : c, alpha && !transparency, o);
  }
  return 0;
}

static uint8_t linear_byte(double x) {
  if (!isfinite(x) || x <= 0)
    return 0;
  if (x >= 1)
    return 255;
  x = x <= 0.0031308 ? 12.92 * x : 1.055 * pow(x, 1.0 / 2.4) - 0.055;
  return (uint8_t)(x * 255 + 0.5);
}
static double srgb_linear(uint8_t v) {
  double x = v / 255.0;
  return x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4);
}

static int hdr_axis(const char **cursor, int *axis, int *reverse) {
  const char *s = *cursor;
  while (isspace((unsigned char)*s))
    s++;
  if ((*s != '+' && *s != '-') || (s[1] != 'X' && s[1] != 'Y') || !isspace((unsigned char)s[2]))
    return -1;
  *axis = s[1] == 'Y';
  *reverse = *axis ? *s == '+' : *s == '-';
  char *end;
  errno = 0;
  long length = strtol(s + 2, &end, 10);
  if (errno || length < 1 || length > INT_MAX)
    return -1;
  *cursor = end;
  return (int)length;
}

static int hdr_scan(const uint8_t *d, size_t n, size_t *offset, uint8_t *scan, int width) {
  size_t p = *offset;
  if (width >= 8 && width <= 32767 && n - p >= 4 && d[p] == 2 && d[p + 1] == 2 && d[p + 2] < 128) {
    if (be16(d + p + 2) != (unsigned)width)
      return -1;
    p += 4;
    for (int c = 0; c < 4; c++)
      for (int x = 0; x < width;) {
        if (p == n)
          return -1;
        unsigned code = d[p++], count = code > 128 ? code - 128 : code;
        if (!count || count > (unsigned)(width - x) || (code > 128 ? 1 : count) > n - p)
          return -1;
        if (code > 128) {
          uint8_t value = d[p++];
          for (unsigned i = 0; i < count; i++)
            scan[4 * x++ + c] = value;
        } else
          for (unsigned i = 0; i < count; i++)
            scan[4 * x++ + c] = d[p++];
      }
  } else {
    unsigned shift = 0;
    for (int x = 0; x < width;) {
      if (n - p < 4)
        return -1;
      if (d[p] == 1 && d[p + 1] == 1 && d[p + 2] == 1) {
        if (!x || shift >= 32)
          return -1;
        uint64_t count = (uint64_t)d[p + 3] << shift;
        if (count > (unsigned)(width - x))
          return -1;
        for (uint64_t i = 0; i < count; i++, x++)
          memcpy(scan + (size_t)4 * x, scan + (size_t)4 * (x - 1), 4);
        shift += 8;
      } else {
        memcpy(scan + (size_t)4 * x++, d + p, 4);
        shift = 0;
      }
      p += 4;
    }
  }
  *offset = p;
  return 0;
}

int hdr_dec(const uint8_t *d, size_t n, img *o) {
  if (n < 20 || (memcmp(d, "#?RADIANCE", 10) && memcmp(d, "#?RGBE", 6)))
    return -1;
  size_t p = 0;
  int format = 0, dimensions[2] = {0}, major = 0, minor = 0, reverse[2] = {0};
  while (p < n && p < 4096) {
    size_t start = p;
    while (p < n && p < 4096 && d[p] != '\n')
      p++;
    if (p == n || p == 4096)
      return -1;
    size_t len = p++ - start;
    if (len && d[start + len - 1] == '\r')
      len--;
    if (len == 22 && !memcmp(d + start, "FORMAT=32-bit_rle_rgbe", 22))
      format = 1;
    if (len && (d[start] == '-' || d[start] == '+') && format) {
      char line[80];
      if (len >= sizeof line || memchr(d + start, 0, len))
        return -1;
      memcpy(line, d + start, len), line[len] = 0;
      const char *next = line;
      int first = hdr_axis(&next, &major, &reverse[0]);
      int second = hdr_axis(&next, &minor, &reverse[1]);
      while (isspace((unsigned char)*next))
        next++;
      if (first < 1 || second < 1 || major == minor || *next)
        return -1;
      dimensions[major] = first, dimensions[minor] = second;
      break;
    }
  }
  int w = dimensions[0], h = dimensions[1];
  int width = dimensions[minor], height = dimensions[major];
  if (!img_size_ok(w, h) || (int64_t)w * h > 16000000 || (size_t)height > (n - p) / 4 || img_alloc(o, w, h))
    return -1;
  uint8_t *scan = malloc((size_t)width * 4);
  if (!scan)
    goto fail;
  uint8_t lut[256][256] = {{0}}, ready[256] = {1};
  for (int y = 0; y < height; y++) {
    if (hdr_scan(d, n, &p, scan, width))
      goto fail;
    int line = reverse[0] ? height - 1 - y : y;
    for (int x = 0; x < width; x++) {
      int position = reverse[1] ? width - 1 - x : x;
      size_t index = major ? (size_t)line * w + position : (size_t)position * w + line;
      uint8_t *dst = o->p + 4 * index;
      const uint8_t *src = scan + (size_t)x * 4;
      unsigned exponent = src[3];
      if (!ready[exponent]) {
        double scale = ldexp(1.0, (int)exponent - 136);
        for (int v = 0; v < 256; v++)
          lut[exponent][v] = linear_byte((v + 0.5) * scale);
        ready[exponent] = 1;
      }
      for (int c = 0; c < 3; c++)
        dst[c] = lut[exponent][src[c]];
      dst[3] = 255;
    }
  }
  free(scan);
  return 0;
fail:
  free(scan), free(o->p);
  o->p = NULL;
  return -1;
}

static int hdr_run(const uint8_t *row, int start, int width) {
  int run = 1;
  while (run < 127 && run < width - start && row[start] == row[start + run])
    run++;
  return run;
}

int hdr_enc(const img *im, buf *o) {
  if (!img_size_ok(im->w, im->h) || im->w > 32767 || (int64_t)im->w * im->h > 16000000)
    return -1;
  char header[100];
  int len = snprintf(header, sizeof header, "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n", im->h, im->w);
  if (len < 0 || (size_t)len >= sizeof header)
    return -1;
  buf_put(o, header, (size_t)len);
  uint8_t *row = malloc((size_t)im->w * 4);
  if (!row)
    return -1;
  double linear[256];
  for (int i = 0; i < 256; i++)
    linear[i] = srgb_linear((uint8_t)i);
  for (int y = 0; y < im->h; y++) {
    for (int x = 0; x < im->w; x++) {
      double c[3], max = 0;
      for (int j = 0; j < 3; j++) {
        c[j] = linear[im->p[((size_t)y * im->w + x) * 4 + j]];
        if (c[j] > max)
          max = c[j];
      }
      uint8_t pixel[4] = {0};
      if (max > 0) {
        int exponent;
        frexp(max, &exponent);
        double scale = ldexp(256.0, -exponent);
        for (int j = 0; j < 3; j++)
          pixel[j] = (uint8_t)(c[j] * scale);
        pixel[3] = (uint8_t)(exponent + 128);
      }
      if (im->w < 8)
        memcpy(row + 4 * x, pixel, 4);
      else
        for (int j = 0; j < 4; j++)
          row[j * im->w + x] = pixel[j];
    }
    if (im->w < 8) {
      buf_put(o, row, (size_t)im->w * 4);
      continue;
    }
    buf_put(o, (uint8_t[]){2, 2, (uint8_t)(im->w >> 8), (uint8_t)im->w}, 4);
    for (int c = 0; c < 4; c++) {
      const uint8_t *plane = row + c * im->w;
      for (int x = 0; x < im->w;) {
        int run = hdr_run(plane, x, im->w);
        if (run >= 4) {
          buf_put(o, (uint8_t[]){(uint8_t)(128 + run), plane[x]}, 2);
          x += run;
        } else {
          int start = x++;
          while (x < im->w && x - start < 128 && hdr_run(plane, x, im->w) < 4)
            x++;
          buf_put(o, (uint8_t[]){(uint8_t)(x - start)}, 1);
          buf_put(o, plane + start, (size_t)(x - start));
        }
      }
    }
  }
  free(row);
  return 0;
}
