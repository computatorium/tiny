#include "im.h"

#ifdef HAVE_OPENJPEG
#include <openjpeg.h>
#include <stdlib.h>
#include <string.h>

#define JP2_MAX_PIXELS 16000000u
#define JP2_MAX_SIDE 32768u

typedef struct {
  const uint8_t *input;
  buf *output;
  size_t size, pos;
} jp2_io;

static OPJ_SIZE_T jp2_read(void *dest, OPJ_SIZE_T n, void *user) {
  jp2_io *io = user;
  size_t count = io->size - io->pos;
  if (!count)
    return (OPJ_SIZE_T)-1;
  if (count > n)
    count = n;
  memcpy(dest, io->input + io->pos, count);
  io->pos += count;
  return count;
}

static OPJ_SIZE_T jp2_write(void *src, OPJ_SIZE_T n, void *user) {
  jp2_io *io = user;
  if (n > io->size - io->pos)
    return (OPJ_SIZE_T)-1;
  if (!n)
    return 0;
  buf *out = io->output;
  size_t end = io->pos + n;
  if (end > out->n) {
    buf_room(out, end - out->n);
    if (io->pos > out->n)
      memset(out->p + out->n, 0, io->pos - out->n);
    out->n = end;
  }
  memcpy(out->p + io->pos, src, n);
  io->pos = end;
  return n;
}

static OPJ_BOOL jp2_seek(OPJ_OFF_T pos, void *user) {
  jp2_io *io = user;
  if (pos < 0 || (uint64_t)pos > io->size)
    return OPJ_FALSE;
  io->pos = (size_t)pos;
  return OPJ_TRUE;
}

static OPJ_OFF_T jp2_skip(OPJ_OFF_T count, void *user) {
  jp2_io *io = user;
  if (count < -(OPJ_OFF_T)io->pos || count > (OPJ_OFF_T)(io->size - io->pos))
    return -1;
  return jp2_seek((OPJ_OFF_T)io->pos + count, user) ? count : -1;
}

static opj_stream_t *jp2_stream(jp2_io *io) {
  opj_stream_t *stream = opj_stream_default_create(io->output ? OPJ_STREAM_WRITE : OPJ_STREAM_READ);
  if (!stream)
    return NULL;
  opj_stream_set_user_data(stream, io, NULL);
  opj_stream_set_user_data_length(stream, io->size);
  opj_stream_set_seek_function(stream, jp2_seek);
  opj_stream_set_skip_function(stream, jp2_skip);
  if (io->output)
    opj_stream_set_write_function(stream, jp2_write);
  else
    opj_stream_set_read_function(stream, jp2_read);
  return stream;
}

static uint32_t jp2_be32(const uint8_t *p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int jp2_size_ok(uint32_t w, uint32_t h) {
  return w <= JP2_MAX_SIDE && h <= JP2_MAX_SIDE && (uint64_t)w * h <= JP2_MAX_PIXELS && img_size_ok((int)w, (int)h);
}

static int jp2_box(const uint8_t *p, size_t n, size_t *header, size_t *length) {
  if (n < 8)
    return 0;
  uint64_t len = jp2_be32(p);
  *header = 8;
  if (len == 1) {
    if (n < 16)
      return 0;
    len = (uint64_t)jp2_be32(p + 8) << 32 | jp2_be32(p + 12);
    *header = 16;
  } else if (len == 0)
    len = n;
  if (len < *header || len > n)
    return 0;
  *length = (size_t)len;
  return 1;
}

static int jp2_codestream_ok(const uint8_t *p, size_t n) {
  // Check the SIZ marker before OpenJPEG allocates per-tile and per-component state.
  if (n < 47 || memcmp(p, "\xff\x4f\xff\x51", 4) || p[n - 2] != 0xff || p[n - 1] != 0xd9)
    return 0;
  unsigned size = (unsigned)p[4] << 8 | p[5], components = (unsigned)p[40] << 8 | p[41];
  uint32_t x1 = jp2_be32(p + 8), y1 = jp2_be32(p + 12), x0 = jp2_be32(p + 16), y0 = jp2_be32(p + 20);
  uint32_t tw = jp2_be32(p + 24), th = jp2_be32(p + 28), tx = jp2_be32(p + 32), ty = jp2_be32(p + 36);
  if (!components || components > 4 || size != 38 + 3 * components || size > n - 6 || x1 <= x0 || y1 <= y0 ||
      !jp2_size_ok(x1 - x0, y1 - y0) || x1 > INT32_MAX || y1 > INT32_MAX || tw == 0 || th == 0 || tw > INT32_MAX ||
      th > INT32_MAX || tx > x0 || ty > y0 || x0 - tx >= tw || y0 - ty >= th)
    return 0;
  for (unsigned k = 0; k < components; k++) {
    const uint8_t *comp = p + 42 + k * 3;
    if ((comp[0] & 127) >= 16 || !comp[1] || !comp[2] || comp[1] > 2 || comp[2] > 2)
      return 0;
  }
  uint64_t tiles_x = ((uint64_t)x1 - tx + tw - 1) / tw, tiles_y = ((uint64_t)y1 - ty + th - 1) / th;
  return tiles_x * tiles_y <= 4096;
}

static int jp2_input_ok(const uint8_t *p, size_t n, int fmt) {
  if (n > JP2_INPUT_LIMIT)
    return 0;
  if (fmt == J2K)
    return jp2_codestream_ok(p, n);
  int codestream = 0;
  while (n) {
    size_t head, len;
    if (!jp2_box(p, n, &head, &len))
      return 0;
    if (!memcmp(p + 4, "jp2c", 4)) {
      if (codestream || !jp2_codestream_ok(p + head, len - head))
        return 0;
      codestream = 1;
    }
    if (!memcmp(p + 4, "pclr", 4))
      return 0;
    if (!memcmp(p + 4, "jp2h", 4)) {
      const uint8_t *child = p + head;
      size_t left = len - head, child_head, child_len;
      while (left) {
        if (!jp2_box(child, left, &child_head, &child_len))
          return 0;
        // Palette decoding expands one full-size plane per palette column.
        if (!memcmp(child + 4, "pclr", 4) && (child_len - child_head < 3 || child[child_head + 2] > 4))
          return 0;
        child += child_len, left -= child_len;
      }
    }
    p += len, n -= len;
  }
  return codestream;
}

static int jp2_sample(OPJ_INT32 value, const opj_image_comp_t *comp) {
  int max = (1 << comp->prec) - 1;
  int64_t sample = (int64_t)value + (comp->sgnd ? 1 << (comp->prec - 1) : 0);
  return sample < 0 ? 0 : sample > max ? max : (int)sample;
}

static uint8_t jp2_scale(int value, unsigned precision) {
  int max = (1 << precision) - 1;
  if (value < 0)
    return 0;
  if (value > max)
    return 255;
  return (uint8_t)((value * 255 + max / 2) / max);
}

static uint8_t jp2_byte(const opj_image_comp_t *comp, size_t i) {
  return jp2_scale(jp2_sample(comp->data[i], comp), comp->prec);
}

static int jp2_chroma(const opj_image_comp_t *comp, uint32_t x, uint32_t y) {
  x /= comp->dx, y /= comp->dy;
  if (x < comp->x0 || y < comp->y0 || x - comp->x0 >= comp->w || y - comp->y0 >= comp->h)
    return 0;
  return jp2_sample(comp->data[(size_t)(y - comp->y0) * comp->w + x - comp->x0], comp);
}

static int jp2_unpack(const opj_image_t *image, int fmt, img *out) {
  uint32_t w = image->x1 - image->x0, h = image->y1 - image->y0;
  const opj_image_comp_t *colors[3], *alpha = NULL;
  OPJ_COLOR_SPACE space = image->color_space;
  unsigned count = 0;
  if (image->numcomps > 4 || space == OPJ_CLRSPC_CMYK || space == OPJ_CLRSPC_EYCC)
    return -1;
  for (uint32_t k = 0; k < image->numcomps; k++) {
    const opj_image_comp_t *c = &image->comps[k];
    if (!c->data || !c->prec || c->prec > 16 || !c->dx || !c->dy)
      return -1;
    // Raw J2K and some JP2 encoders omit channel definitions for trailing alpha.
    int implicit_alpha =
        !alpha && k == image->numcomps - 1 &&
        (image->numcomps == 2 ||
         (image->numcomps == 4 && (fmt == J2K || space == OPJ_CLRSPC_SRGB || space == OPJ_CLRSPC_SYCC)));
    if (c->alpha || implicit_alpha) {
      if (alpha || c->alpha > 2)
        return -1;
      alpha = c;
    } else {
      if (count == 3)
        return -1;
      colors[count++] = c;
    }
  }
  if (count != 1 && count != 3)
    return -1;
  if (count == 1)
    space = OPJ_CLRSPC_GRAY;
  else if (space == OPJ_CLRSPC_UNKNOWN || space == OPJ_CLRSPC_UNSPECIFIED)
    space = OPJ_CLRSPC_SRGB;
  if (fmt == J2K && count == 3 && (colors[1]->dx != 1 || colors[1]->dy != 1))
    space = OPJ_CLRSPC_SYCC;
  int ycc = space == OPJ_CLRSPC_SYCC && count == 3;
  if (!ycc && !(space == OPJ_CLRSPC_GRAY && count == 1) && !(space == OPJ_CLRSPC_SRGB && count == 3))
    return -1;
  for (unsigned k = 0; k < count + (alpha != NULL); k++) {
    const opj_image_comp_t *c = k == count ? alpha : colors[k];
    unsigned dx = ycc && k > 0 && k < 3 ? colors[1]->dx : 1;
    unsigned dy = ycc && k > 0 && k < 3 ? colors[1]->dy : 1;
    if (dx > 2 || dy > dx || c->dx != dx || c->dy != dy || c->x0 != (image->x0 + dx - 1) / dx ||
        c->y0 != (image->y0 + dy - 1) / dy || c->w != (image->x1 + dx - 1) / dx - c->x0 ||
        c->h != (image->y1 + dy - 1) / dy - c->y0 || (ycc && k < 3 && (c->prec != colors[0]->prec || c->sgnd)))
      return -1;
  }
  if (img_alloc(out, (int)w, (int)h))
    return -1;
  const opj_image_comp_t *first = colors[0];
  unsigned precision = first->prec;
  int center = 1 << (precision - 1);
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++) {
      size_t i = (size_t)y * w + x;
      uint8_t *dst = out->p + i * 4;
      if (ycc) {
        int luma = jp2_sample(first->data[i], first);
        int cb = jp2_chroma(colors[1], image->x0 + x, image->y0 + y) - center;
        int cr = jp2_chroma(colors[2], image->x0 + x, image->y0 + y) - center;
        dst[0] = jp2_scale(luma + (int)(1.402 * cr), precision);
        dst[1] = jp2_scale(luma - (int)(0.344 * cb + 0.714 * cr), precision);
        dst[2] = jp2_scale(luma + (int)(1.772 * cb), precision);
      } else if (count == 1)
        dst[0] = dst[1] = dst[2] = jp2_byte(first, i);
      else
        for (unsigned k = 0; k < 3; k++)
          dst[k] = jp2_byte(colors[k], i);
      dst[3] = alpha ? jp2_byte(alpha, i) : 255;
    }
  if (alpha && alpha->alpha == 2)
    im_unpremultiply(out);
  return 0;
}

static int jp2_threads(opj_codec_t *codec) {
  return !opj_has_thread_support() || opj_codec_set_threads(codec, nthreads());
}

static int jp2_dec(const uint8_t *d, size_t n, int fmt, img *out) {
  if (!jp2_input_ok(d, n, fmt))
    return -1;
  jp2_io io = {.input = d, .size = n};
  opj_stream_t *stream = jp2_stream(&io);
  opj_codec_t *codec = opj_create_decompress(fmt == JP2 ? OPJ_CODEC_JP2 : OPJ_CODEC_J2K);
  opj_image_t *image = NULL;
  opj_dparameters_t params;
  opj_set_default_decoder_parameters(&params);
  int result = -1;
  if (stream && codec && opj_setup_decoder(codec, &params) && opj_decoder_set_strict_mode(codec, OPJ_TRUE) &&
      jp2_threads(codec) && opj_read_header(stream, codec, &image) && opj_decode(codec, stream, image) &&
      opj_end_decompress(codec, stream))
    result = jp2_unpack(image, fmt, out);
  if (image)
    opj_image_destroy(image);
  if (codec)
    opj_destroy_codec(codec);
  if (stream)
    opj_stream_destroy(stream);
  return result;
}

static int jp2_enc(const img *im, int fmt, const wopt *opt, buf *out) {
  if (!jp2_size_ok((uint32_t)im->w, (uint32_t)im->h))
    return -1;
  int channels = img_channels(im);
  opj_image_cmptparm_t components[4] = {0};
  for (int c = 0; c < channels; c++)
    components[c] = (opj_image_cmptparm_t){.dx = 1, .dy = 1, .w = im->w, .h = im->h, .prec = 8};
  opj_image_t *image = opj_image_create(channels, components, channels <= 2 ? OPJ_CLRSPC_GRAY : OPJ_CLRSPC_SRGB);
  if (!image)
    return -1;
  image->x1 = im->w, image->y1 = im->h;
  if (!(channels % 2))
    image->comps[channels - 1].alpha = 1;
  for (int c = 0; c < channels; c++) {
    int input_channel = c == channels - 1 && !(channels % 2) ? 3 : c;
    OPJ_INT32 *plane = image->comps[c].data;
    for (size_t i = 0, size = (size_t)im->w * im->h; i < size; i++)
      plane[i] = im->p[i * 4 + input_channel];
  }
  opj_cparameters_t params;
  opj_set_default_encoder_parameters(&params);
  int min_side = im->w < im->h ? im->w : im->h;
  int resolutions = 1;
  for (; min_side >= 2 && resolutions < params.numresolution; min_side /= 2)
    resolutions++;
  params.numresolution = resolutions;
  params.tcp_numlayers = 1;
  params.tcp_mct = channels >= 3;
  if (opt->lossless) {
    params.cp_disto_alloc = 1;
    params.tcp_rates[0] = 0;
  } else {
    int quality = opt->q < 0 ? 85 : opt->q;
    params.irreversible = 1;
    params.cp_fixed_quality = 1;
    params.tcp_distoratio[0] = 20.0f + quality * 0.45f;
  }

  buf encoded = {0};
  jp2_io io = {.output = &encoded, .size = JP2_INPUT_LIMIT};
  opj_stream_t *stream = jp2_stream(&io);
  opj_codec_t *codec = opj_create_compress(fmt == JP2 ? OPJ_CODEC_JP2 : OPJ_CODEC_J2K);
  int ok = stream && codec && opj_setup_encoder(codec, &params, image) && jp2_threads(codec) &&
           opj_start_compress(codec, image, stream) && opj_encode(codec, stream) && opj_end_compress(codec, stream);
  if (codec)
    opj_destroy_codec(codec);
  if (stream)
    opj_stream_destroy(stream);
  opj_image_destroy(image);
  if (ok)
    buf_put(out, encoded.p, encoded.n);
  free(encoded.p);
  return ok ? 0 : -1;
}

const rung rung_openjpeg = {"openjpeg", BIT(JP2) | BIT(J2K), BIT(JP2) | BIT(J2K), jp2_dec, jp2_enc};
#endif
