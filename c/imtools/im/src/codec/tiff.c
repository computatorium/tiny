#ifdef HAVE_TIFF
#include "im.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define TIFF tiff_handle
#include <tiffio.h>
#undef TIFF

#define TIFF_MAX_PIXELS (64u * 1024 * 1024)

typedef struct {
  const uint8_t *in;
  buf *out;
  size_t pos, len;
  int error;
} tiff_stream;

static tmsize_t tiff_read(thandle_t h, void *data, tmsize_t n) {
  tiff_stream *s = h;
  if (n < 0)
    return -1;
  if (s->pos >= s->len)
    return 0;
  size_t count = (size_t)n < s->len - s->pos ? (size_t)n : s->len - s->pos;
  memcpy(data, (s->out ? s->out->p : s->in) + s->pos, count);
  s->pos += count;
  return (tmsize_t)count;
}

static tmsize_t tiff_write(thandle_t h, void *data, tmsize_t n) {
  tiff_stream *s = h;
  if (!s->out || n < 0 || s->pos > SIZE_MAX - (size_t)n)
    return -1;
  if (!n)
    return 0;
  size_t end = s->pos + (size_t)n;
  if (end > s->len) {
    buf_room(s->out, end - s->len);
    if (s->pos > s->len)
      memset(s->out->p + s->len, 0, s->pos - s->len);
    s->out->n = s->len = end;
  }
  memcpy(s->out->p + s->pos, data, (size_t)n);
  s->pos = end;
  return n;
}

static toff_t tiff_seek(thandle_t h, toff_t off, int whence) {
  tiff_stream *s = h;
  size_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? s->pos : s->len;
  if (whence != SEEK_SET && off > INT64_MAX) {
    toff_t back = 0 - off;
    if (back > base)
      return (toff_t)-1;
    s->pos = base - (size_t)back;
  } else {
    if (off > SIZE_MAX - base)
      return (toff_t)-1;
    s->pos = base + (size_t)off;
  }
  return (toff_t)s->pos;
}

static toff_t tiff_size(thandle_t h) { return ((tiff_stream *)h)->len; }

static int tiff_close(thandle_t h) {
  (void)h;
  return 0;
}

static int tiff_report(tiff_handle *t, void *user, const char *module, const char *fmt, va_list ap) {
  (void)t, (void)module, (void)fmt, (void)ap;
  if (user)
    ((tiff_stream *)user)->error = 1;
  return 1;
}

static tiff_handle *tiff_open(tiff_stream *s, const char *mode) {
  TIFFOpenOptions *opts = TIFFOpenOptionsAlloc();
  if (!opts)
    return NULL;
  TIFFOpenOptionsSetMaxSingleMemAlloc(opts, 256 * 1024 * 1024);
#if TIFFLIB_VERSION >= 20240911
  TIFFOpenOptionsSetMaxCumulatedMemAlloc(opts, 512 * 1024 * 1024);
#endif
  TIFFOpenOptionsSetErrorHandlerExtR(opts, tiff_report, s);
  TIFFOpenOptionsSetWarningHandlerExtR(opts, tiff_report, NULL);
  tiff_handle *t =
      TIFFClientOpenExt("im", mode, s, tiff_read, tiff_write, tiff_seek, tiff_close, tiff_size, NULL, NULL, opts);
  TIFFOpenOptionsFree(opts);
  return t;
}

static int tiff_size_ok(uint32_t w, uint32_t h) {
  return w <= INT_MAX && h <= INT_MAX && (uint64_t)w * h <= TIFF_MAX_PIXELS && img_size_ok((int)w, (int)h);
}

typedef struct {
  uint16_t samples, planar;
  int bytes, white, associated;
} tiff_alpha;

static int tiff_alpha_layout(tiff_handle *t, tiff_alpha *layout) {
  uint16_t bits, sample_fmt, photo, samples, planar, extra_count, *extra;
  TIFFGetFieldDefaulted(t, TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted(t, TIFFTAG_SAMPLEFORMAT, &sample_fmt);
  TIFFGetFieldDefaulted(t, TIFFTAG_SAMPLESPERPIXEL, &samples);
  TIFFGetFieldDefaulted(t, TIFFTAG_PLANARCONFIG, &planar);
  if ((bits != 8 && bits != 16) || sample_fmt != SAMPLEFORMAT_UINT ||
      (planar != PLANARCONFIG_CONTIG && planar != PLANARCONFIG_SEPARATE) ||
      !TIFFGetField(t, TIFFTAG_PHOTOMETRIC, &photo) || !TIFFGetField(t, TIFFTAG_EXTRASAMPLES, &extra_count, &extra) ||
      extra_count != 1)
    return 0;
  int gray = photo == PHOTOMETRIC_MINISBLACK || photo == PHOTOMETRIC_MINISWHITE;
  int associated = extra[0] == EXTRASAMPLE_ASSOCALPHA;
  if ((gray ? samples != 2 : photo != PHOTOMETRIC_RGB || samples != 4) ||
      !(extra[0] == EXTRASAMPLE_UNASSALPHA || (gray && associated)))
    return 0;
  *layout = (tiff_alpha){samples, planar, bits / 8, photo == PHOTOMETRIC_MINISWHITE, associated};
  return 1;
}

// The RGBA reader premultiplies RGB and handles grayscale alpha inconsistently.
static void tiff_alpha_row(uint8_t *dst, const uint8_t *src, uint32_t w, uint16_t first, int channels,
                           const tiff_alpha *layout) {
  if (channels == 4 && layout->bytes == 1) {
    memcpy(dst, src, (size_t)w * 4);
    return;
  }
  for (uint32_t x = 0; x < w; x++, dst += 4) {
    for (int c = first; c < first + channels; c++, src += layout->bytes) {
      uint8_t v;
      if (layout->bytes == 1)
        v = *src;
      else {
        uint16_t sample;
        memcpy(&sample, src, sizeof sample);
        v = (uint8_t)((sample + 128u) / 257u);
      }
      if (layout->samples == 4)
        dst[c] = v;
      else if (c == 0)
        dst[0] = dst[1] = dst[2] = layout->white ? 255 - v : v;
      else
        dst[3] = v;
    }
  }
}

static int tiff_alpha_strips(tiff_handle *t, img *o, uint32_t w, uint32_t h, const tiff_alpha *layout) {
  int channels = layout->planar == PLANARCONFIG_CONTIG ? layout->samples : 1;
  size_t size = (size_t)w * channels * layout->bytes;
  if (TIFFScanlineSize64(t) != size)
    return 0;
  int ok = 1;
  if (channels == 4 && layout->bytes == 1) {
    for (uint32_t y = 0; y < h && ok; y++)
      ok = TIFFReadScanline(t, o->p + (size_t)y * w * 4, y, 0) == 1;
    return ok;
  }
  uint8_t *row = malloc(size);
  if (!row)
    return 0;
  for (uint16_t sample = 0; sample < layout->samples && ok; sample += channels)
    for (uint32_t y = 0; y < h && ok; y++) {
      ok = TIFFReadScanline(t, row, y, sample) == 1;
      if (ok)
        tiff_alpha_row(o->p + (size_t)y * w * 4, row, w, sample, channels, layout);
    }
  free(row);
  return ok;
}

static int tiff_alpha_tiles(tiff_handle *t, img *o, uint32_t w, uint32_t h, const tiff_alpha *layout) {
  uint32_t tw, th;
  if (!TIFFGetField(t, TIFFTAG_TILEWIDTH, &tw) || !TIFFGetField(t, TIFFTAG_TILELENGTH, &th) || !tiff_size_ok(tw, th))
    return 0;
  int channels = layout->planar == PLANARCONFIG_CONTIG ? layout->samples : 1;
  size_t stride = (size_t)tw * channels * layout->bytes, size = stride * th;
  if (TIFFTileSize64(t) != size)
    return 0;
  uint8_t *tile = malloc(size);
  if (!tile)
    return 0;
  int ok = 1;
  for (uint16_t sample = 0; sample < layout->samples && ok; sample += channels)
    for (uint32_t y = 0; y < h && ok; y += th)
      for (uint32_t x = 0; x < w && ok; x += tw) {
        ok = TIFFReadTile(t, tile, x, y, 0, sample) == (tmsize_t)size;
        if (!ok)
          break;
        uint32_t nx = w - x < tw ? w - x : tw, ny = h - y < th ? h - y : th;
        for (uint32_t row = 0; row < ny; row++)
          tiff_alpha_row(o->p + ((size_t)(y + row) * w + x) * 4, tile + row * stride, nx, sample, channels, layout);
      }
  free(tile);
  return ok;
}

static int tiff_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  (void)fmt;
  tiff_stream stream = {.in = d, .len = n};
  tiff_handle *t = tiff_open(&stream, "r");
  if (!t)
    return -1;
  uint32_t w, h;
  uint16_t orientation;
  TIFFGetFieldDefaulted(t, TIFFTAG_ORIENTATION, &orientation);
  // Decode rows in stored order so the shared transform can apply any TIFF orientation.
  if (stream.error || !TIFFGetField(t, TIFFTAG_IMAGEWIDTH, &w) || !TIFFGetField(t, TIFFTAG_IMAGELENGTH, &h) ||
      !TIFFSetField(t, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT) || !tiff_size_ok(w, h) ||
      img_alloc(o, (int)w, (int)h)) {
    TIFFClose(t);
    return -1;
  }
  tiff_alpha layout;
  int ok;
  if (tiff_alpha_layout(t, &layout)) {
    ok = TIFFIsTiled(t) ? tiff_alpha_tiles(t, o, w, h, &layout) : tiff_alpha_strips(t, o, w, h, &layout);
    if (ok && layout.associated)
      im_unpremultiply(o);
  } else {
    uint32_t *pixels = (uint32_t *)o->p;
    ok = TIFFReadRGBAImageOriented(t, w, h, pixels, ORIENTATION_TOPLEFT, 1);
    if (ok) {
      for (size_t i = 0; i < (size_t)w * h; i++) {
        uint32_t p = pixels[i];
        uint8_t *rgba = o->p + i * 4;
        rgba[0] = TIFFGetR(p), rgba[1] = TIFFGetG(p), rgba[2] = TIFFGetB(p), rgba[3] = TIFFGetA(p);
      }
      im_unpremultiply(o);
    }
  }
  TIFFClose(t);
  if (!ok || stream.error || im_orient(o, orientation)) {
    free(o->p);
    *o = (img){0};
    return -1;
  }
  return 0;
}

static int tiff_enc(const img *im, int fmt, const wopt *opt, buf *out) {
  (void)fmt;
  if (!tiff_size_ok((uint32_t)im->w, (uint32_t)im->h))
    return -1;
  buf encoded = {0};
  tiff_stream stream = {.out = &encoded};
  tiff_handle *t = tiff_open(&stream, "w");
  if (!t) {
    free(encoded.p);
    return -1;
  }
  int channels = img_channels(im), alpha = channels % 2 == 0;
  uint16_t photo = channels <= 2 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB;
  uint16_t compression = TIFFIsCODECConfigured(COMPRESSION_LZW) ? COMPRESSION_LZW : COMPRESSION_NONE;
  int ok =
      TIFFSetField(t, TIFFTAG_IMAGEWIDTH, (uint32_t)im->w) && TIFFSetField(t, TIFFTAG_IMAGELENGTH, (uint32_t)im->h) &&
      TIFFSetField(t, TIFFTAG_BITSPERSAMPLE, 8) && TIFFSetField(t, TIFFTAG_SAMPLESPERPIXEL, channels) &&
      TIFFSetField(t, TIFFTAG_PHOTOMETRIC, photo) && TIFFSetField(t, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG) &&
      TIFFSetField(t, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT) && TIFFSetField(t, TIFFTAG_COMPRESSION, compression) &&
      TIFFSetField(t, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(t, 0));
  if (ok && alpha) {
    uint16_t extra = EXTRASAMPLE_UNASSALPHA;
    ok = TIFFSetField(t, TIFFTAG_EXTRASAMPLES, 1, &extra);
  }
  if (ok && compression == COMPRESSION_LZW && opt->effort != 0)
    ok = TIFFSetField(t, TIFFTAG_PREDICTOR, PREDICTOR_HORIZONTAL);
  uint8_t *row = ok ? malloc((size_t)im->w * channels) : NULL;
  ok = row != NULL;
  for (int y = 0; y < im->h && ok; y++) {
    pack_row(row, im->p + (size_t)y * im->w * 4, im->w, channels);
    ok = TIFFWriteScanline(t, row, (uint32_t)y, 0) == 1;
  }
  free(row);
  if (ok)
    ok = TIFFWriteDirectory(t);
  TIFFClose(t);
  if (ok && !stream.error)
    buf_put(out, encoded.p, encoded.n);
  free(encoded.p);
  return ok && !stream.error ? 0 : -1;
}

const rung rung_tiff = {"libtiff", BIT(TIFF), BIT(TIFF), tiff_dec, tiff_enc};

#endif
