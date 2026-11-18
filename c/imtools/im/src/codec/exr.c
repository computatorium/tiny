#include "im.h"
#ifdef HAVE_OPENEXR
#include <OpenEXR/OpenEXRConfig.h>
#include <OpenEXR/openexr.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  const uint8_t *p;
  size_t n;
} exr_mem;

static int64_t exr_size(exr_const_context_t ctxt, void *user) {
  (void)ctxt;
  return (int64_t)((exr_mem *)user)->n;
}
static int64_t exr_read(exr_const_context_t ctxt, void *user, void *dst, uint64_t len, uint64_t offset,
                        exr_stream_error_func_ptr_t error) {
  (void)ctxt;
  (void)error;
  exr_mem *m = user;
  if (offset >= m->n)
    return 0;
  size_t remaining = m->n - (size_t)offset;
  size_t bytes = len < remaining ? (size_t)len : remaining;
  if (bytes)
    memcpy(dst, m->p + (size_t)offset, bytes);
  return (int64_t)bytes;
}
static int exr_component(const char *name) {
  if (!name[0] || name[1])
    return -1;
  switch (name[0]) {
  case 'R':
    return 0;
  case 'G':
    return 1;
  case 'B':
    return 2;
  case 'A':
    return 3;
  default:
    return -1;
  }
}

static uint8_t display(double linear) {
  if (!isfinite(linear) || linear <= 0)
    return 0;
  if (linear >= 1)
    return 255;
  double x = linear <= 0.0031308 ? 12.92 * linear : 1.055 * pow(linear, 1.0 / 2.4) - 0.055;
  return (uint8_t)(x * 255 + 0.5);
}

static int exr_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  (void)fmt;
  if (n < 8 || n > EXR_INPUT_LIMIT)
    return -1;
  exr_mem mem = {d, n};
  exr_context_initializer_t init = EXR_DEFAULT_CONTEXT_INITIALIZER;
  init.user_data = &mem, init.read_fn = exr_read, init.size_fn = exr_size;
  init.max_image_width = init.max_image_height = 8192;
  exr_context_t ctx = NULL;
  if (exr_start_read(&ctx, "memory.exr", &init) != EXR_ERR_SUCCESS)
    return -1;
  int r = -1, parts;
  exr_storage_t storage;
  exr_attr_box2i_t box;
  const exr_attr_chlist_t *list;
  img out = {0};
  float *rgba = NULL;
  exr_decode_pipeline_t pipe = {0};
#if OPENEXR_VERSION_MAJOR > 3 || (OPENEXR_VERSION_MAJOR == 3 && OPENEXR_VERSION_MINOR >= 3)
  pipe.pipe_size = sizeof pipe;
#endif
  int initialized = 0;
  if (exr_get_count(ctx, &parts) || parts != 1 || exr_get_storage(ctx, 0, &storage) ||
      storage != EXR_STORAGE_SCANLINE || exr_get_data_window(ctx, 0, &box) || exr_get_channels(ctx, 0, &list) ||
      list->num_channels < 3 || list->num_channels > 4)
    goto done;
  int required = 0;
  for (int i = 0; i < list->num_channels; i++) {
    const exr_attr_chlist_entry_t *ch = &list->entries[i];
    if (ch->name.length != 1 || ch->x_sampling != 1 || ch->y_sampling != 1)
      goto done;
    int component = exr_component(ch->name.str);
    if (component < 0 || (required & (1 << component)))
      goto done;
    required |= 1 << component;
  }
  if ((required & 7) != 7)
    goto done;
  int64_t w = (int64_t)box.max.x - box.min.x + 1, h = (int64_t)box.max.y - box.min.y + 1;
  if (w < 1 || h < 1 || w > 8192 || h > 8192 || w * h > 4000000 || !img_size_ok((int)w, (int)h))
    goto done;
  int32_t chunk_count, lines;
  if (exr_get_chunk_count(ctx, 0, &chunk_count) || exr_get_scanlines_per_chunk(ctx, 0, &lines) || lines < 1 ||
      chunk_count != (h + lines - 1) / lines)
    goto done;
  size_t chunk_rows = lines < h ? lines : h;
  // Planar output avoids the faulty reverse-interleaved half conversion in OpenEXR 3.1.
  size_t plane = (size_t)w * chunk_rows;
  rgba = malloc(plane * 4 * sizeof(float));
  if (!rgba || img_alloc(&out, (int)w, (int)h))
    goto done;
  for (int32_t i = 0; i < chunk_count; i++) {
    exr_chunk_info_t info;
    int64_t y = (int64_t)box.min.y + (int64_t)i * lines;
    if (y < box.min.y || y > box.max.y || exr_read_scanline_chunk_info(ctx, 0, (int32_t)y, &info) ||
        info.start_y != y || info.width != w || info.height != (box.max.y - y + 1 < lines ? box.max.y - y + 1 : lines))
      goto done;
#if OPENEXR_VERSION_MAJOR == 3 && OPENEXR_VERSION_MINOR < 3
    // Older OpenEXR interprets equal-size B44 chunks as compressed even when newer writers stored raw pixels.
    if ((info.compression == EXR_COMPRESSION_B44 || info.compression == EXR_COMPRESSION_B44A) &&
        info.packed_size == info.unpacked_size)
      goto done;
#endif
    if (!initialized) {
      if (exr_decoding_initialize(ctx, 0, &info, &pipe))
        goto done;
      initialized = 1;
      int found = 0;
      for (int c = 0; c < pipe.channel_count; c++) {
        exr_coding_channel_info_t *ch = &pipe.channels[c];
        int component = exr_component(ch->channel_name);
        if (component < 0 || ch->x_samples != 1 || ch->y_samples != 1 || ch->width != w || ch->height != info.height)
          goto done;
        ch->user_data_type = EXR_PIXEL_FLOAT;
        ch->user_bytes_per_element = sizeof(float);
        ch->user_pixel_stride = sizeof(float);
        ch->user_line_stride = (int32_t)w * sizeof(float);
        ch->decode_to_ptr = (uint8_t *)(rgba + (size_t)component * plane);
        found |= 1 << component;
      }
      if (found != required || exr_decoding_choose_default_routines(ctx, 0, &pipe))
        goto done;
    } else if (exr_decoding_update(ctx, 0, &info, &pipe))
      goto done;
    if (exr_decoding_run(ctx, 0, &pipe))
      goto done;
    uint8_t *dst = out.p + (size_t)(y - box.min.y) * (size_t)w * 4;
    for (size_t j = 0; j < (size_t)w * info.height; j++, dst += 4) {
      float a = required & 8 ? rgba[3 * plane + j] : 1;
      if (!isfinite(a) || a < 0)
        a = 0;
      // Alpha-zero EXR pixels can carry emissive RGB.
      double divisor = a > 0 ? a : 1;
      for (int c = 0; c < 3; c++)
        dst[c] = display(rgba[(size_t)c * plane + j] / divisor);
      dst[3] = a >= 1 ? 255 : (uint8_t)(a * 255 + 0.5);
    }
  }
  *o = out;
  out.p = NULL;
  r = 0;
done:
  if (initialized)
    exr_decoding_destroy(ctx, &pipe);
  free(out.p);
  free(rgba);
  exr_finish(&ctx);
  return r;
}
static int64_t exr_write(exr_const_context_t ctxt, void *user, const void *src, uint64_t len, uint64_t offset,
                         exr_stream_error_func_ptr_t error) {
  (void)ctxt;
  (void)error;
  buf *b = user;
  if (offset > EXR_INPUT_LIMIT || len > EXR_INPUT_LIMIT - offset)
    return -1;
  if (!len)
    return 0;
  size_t end = (size_t)(offset + len);
  if (end > b->n) {
    uint8_t *tail = buf_room(b, end - b->n);
    if (offset > b->n)
      memset(tail, 0, (size_t)offset - b->n);
    b->n = end;
  }
  memcpy(b->p + (size_t)offset, src, (size_t)len);
  return (int64_t)len;
}
static float linear(uint8_t v) {
  float x = v / 255.f;
  return x <= 0.04045f ? x / 12.92f : powf((x + 0.055f) / 1.055f, 2.4f);
}
static int exr_enc(const img *im, int fmt, const wopt *opt, buf *out) {
  (void)fmt;
  (void)opt;
  if (!img_size_ok(im->w, im->h) || im->w > 8192 || im->h > 8192 || (int64_t)im->w * im->h > 4000000)
    return -1;
  float *rgba = NULL;
  buf encoded = {0};
  exr_context_initializer_t init = EXR_DEFAULT_CONTEXT_INITIALIZER;
  init.user_data = &encoded, init.write_fn = exr_write;
  exr_context_t ctx = NULL;
  exr_encode_pipeline_t pipe = {0};
#if OPENEXR_VERSION_MAJOR > 3 || (OPENEXR_VERSION_MAJOR == 3 && OPENEXR_VERSION_MINOR >= 3)
  pipe.pipe_size = sizeof pipe;
#endif
  int initialized = 0;
  int r = -1, part;
  if (exr_start_write(&ctx, "memory.exr", EXR_WRITE_FILE_DIRECTLY, &init) ||
      exr_add_part(ctx, NULL, EXR_STORAGE_SCANLINE, &part) ||
      exr_initialize_required_attr_simple(ctx, part, im->w, im->h, EXR_COMPRESSION_ZIP) ||
      exr_add_channel(ctx, part, "R", EXR_PIXEL_FLOAT, EXR_PERCEPTUALLY_LINEAR, 1, 1) ||
      exr_add_channel(ctx, part, "G", EXR_PIXEL_FLOAT, EXR_PERCEPTUALLY_LINEAR, 1, 1) ||
      exr_add_channel(ctx, part, "B", EXR_PIXEL_FLOAT, EXR_PERCEPTUALLY_LINEAR, 1, 1) ||
      exr_add_channel(ctx, part, "A", EXR_PIXEL_FLOAT, EXR_PERCEPTUALLY_LINEAR, 1, 1) || exr_write_header(ctx))
    goto finish;
  int lines;
  if (exr_get_scanlines_per_chunk(ctx, part, &lines) || lines < 1)
    goto finish;
  size_t chunk_rows = lines < im->h ? lines : im->h;
  rgba = malloc((size_t)im->w * chunk_rows * 4 * sizeof(float));
  if (!rgba)
    goto finish;
  float linear_table[256];
  for (int i = 0; i < 256; i++)
    linear_table[i] = linear((uint8_t)i);
  for (int y = 0; y < im->h; y += lines) {
    exr_chunk_info_t info;
    if (exr_write_scanline_chunk_info(ctx, part, y, &info))
      goto finish;
    const uint8_t *src = im->p + (size_t)y * im->w * 4;
    for (size_t i = 0; i < (size_t)im->w * info.height; i++, src += 4) {
      float a = src[3] / 255.f;
      for (int c = 0; c < 3; c++)
        rgba[i * 4 + c] = linear_table[src[c]] * a;
      rgba[i * 4 + 3] = a;
    }
    if (!initialized) {
      if (exr_encoding_initialize(ctx, part, &info, &pipe))
        goto finish;
      initialized = 1;
      int found = 0;
      for (int c = 0; c < pipe.channel_count; c++) {
        exr_coding_channel_info_t *ch = &pipe.channels[c];
        int component = exr_component(ch->channel_name);
        if (component < 0)
          goto finish;
        ch->user_data_type = EXR_PIXEL_FLOAT;
        ch->user_bytes_per_element = sizeof(float);
        ch->user_pixel_stride = 4 * sizeof(float);
        ch->user_line_stride = im->w * 4 * sizeof(float);
        ch->encode_from_ptr = (const uint8_t *)(rgba + component);
        found |= 1 << component;
      }
      if (found != 15 || exr_encoding_choose_default_routines(ctx, part, &pipe))
        goto finish;
    } else if (exr_encoding_update(ctx, part, &info, &pipe))
      goto finish;
    if (exr_encoding_run(ctx, part, &pipe))
      goto finish;
  }
  r = 0;
finish:
  if (initialized)
    exr_encoding_destroy(ctx, &pipe);
  if (ctx && exr_finish(&ctx))
    r = -1;
  if (!r) {
    if (!out->p) {
      *out = encoded;
      encoded.p = NULL;
    } else
      buf_put(out, encoded.p, encoded.n);
  }
  free(encoded.p);
  free(rgba);
  return r;
}
const rung rung_exr = {"openexr", BIT(EXR), BIT(EXR), exr_dec, exr_enc};
#endif
