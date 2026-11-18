#include "im.h"

#ifdef HAVE_GIFLIB
#include "palette.h"
#include <gif_lib.h>
#include <stdlib.h>
#include <string.h>

enum { GIF_COLORS = 256, HASH_SIZE = 512 };

typedef struct {
  uint32_t rgb;
  int index;
} color_slot;

static color_slot *find_color(color_slot *table, const uint8_t *p) {
  uint32_t rgb = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
  unsigned h = (rgb * 2654435761u) >> 23;
  while (table[h].index && table[h].rgb != rgb)
    h = (h + 1) % HASH_SIZE;
  return &table[h];
}

static int bin_key(const uint8_t *p) { return (p[0] >> 3) << 10 | (p[1] >> 3) << 5 | p[2] >> 3; }

static int gif_write(GifFileType *gif, const GifByteType *data, int n) {
  buf_put(gif->UserData, data, (size_t)n);
  return n;
}

static int gif_enc(const img *im, int fmt, const wopt *opt, buf *out) {
  (void)fmt;
  if (!img_size_ok(im->w, im->h) || im->w > 65535 || im->h > 65535)
    return -1;
  size_t np = (size_t)im->w * im->h;
  const uint8_t *transparent = NULL;
  for (size_t i = 0; i < np; i++) {
    const uint8_t *p = im->p + i * 4;
    if (p[3] == 255)
      continue;
    if (opt->lossless && (p[3] || (transparent && memcmp(p, transparent, 3))))
      return -1;
    if (p[3] < 128) {
      transparent = p;
      if (!opt->lossless)
        break;
    }
  }
  color_slot table[HASH_SIZE] = {{0}};
  GifColorType palette[GIF_COLORS] = {{0}};
  int trans = transparent != NULL;
  if (opt->lossless && transparent)
    palette[0] = (GifColorType){transparent[0], transparent[1], transparent[2]};
  int count = trans;
  uint8_t lookup[IM_PALETTE_BINS];
  int quantized = 0;
  for (size_t i = 0; i < np; i++) {
    const uint8_t *p = im->p + i * 4;
    if (p[3] < 128)
      continue;
    color_slot *s = find_color(table, p);
    if (s->index)
      continue;
    if (count == GIF_COLORS) {
      if (opt->lossless)
        return -1;
      im_palette reduced;
      if (im_palette_indexed(im, &reduced, GIF_COLORS - trans, 128, lookup))
        return -1;
      for (int j = 0; j < reduced.count; j++) {
        const uint8_t *rgb = reduced.rgb[j];
        palette[j + trans] = (GifColorType){rgb[0], rgb[1], rgb[2]};
      }
      count = reduced.count + trans;
      quantized = 1;
      break;
    }
    palette[count] = (GifColorType){p[0], p[1], p[2]};
    *s = (color_slot){(uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2], ++count};
  }
  int padded = 2;
  while (padded < count)
    padded *= 2;
  ColorMapObject *map = GifMakeMapObject(padded, palette);
  GifPixelType *row = malloc((size_t)im->w);
  GifFileType *gif = map && row ? EGifOpen(out, gif_write, NULL) : NULL;
  int ok = 0;
  if (gif) {
    EGifSetGifVersion(gif, trans != 0);
    ok = EGifPutScreenDesc(gif, im->w, im->h, 8, 0, map) == GIF_OK;
    if (ok && trans) {
      GraphicsControlBlock control = {.TransparentColor = 0};
      GifByteType ext[4];
      size_t len = EGifGCBToExtension(&control, ext);
      ok = EGifPutExtension(gif, GRAPHICS_EXT_FUNC_CODE, (int)len, ext) == GIF_OK;
    }
    if (ok)
      ok = EGifPutImageDesc(gif, 0, 0, im->w, im->h, false, NULL) == GIF_OK;
    for (int y = 0; ok && y < im->h; y++) {
      const uint8_t *p = im->p + (size_t)y * im->w * 4;
      for (int x = 0; x < im->w; x++, p += 4)
        row[x] = p[3] < 128  ? 0
                 : quantized ? (uint8_t)(lookup[bin_key(p)] + trans)
                             : (uint8_t)(find_color(table, p)->index - 1);
      ok = EGifPutLine(gif, row, im->w) == GIF_OK;
    }
    ok = EGifCloseFile(gif, NULL) == GIF_OK && ok;
  }
  if (map)
    GifFreeMapObject(map);
  free(row);
  return ok ? 0 : -1;
}

const rung rung_giflib = {"giflib", 0, BIT(GIF), NULL, gif_enc};
#endif
