#include "im.h"
#ifdef HAVE_LIBRAW
#include <libraw/libraw.h>
#ifdef _OPENMP
#include <omp.h>
#endif

static int raw_dec(const uint8_t *d, size_t n, int fmt, img *out) {
  (void)fmt;
  if (!n || n > RAW_INPUT_LIMIT)
    return -1;
  libraw_data_t *raw = libraw_init(LIBRAW_OPTIONS_NO_DATAERR_CALLBACK);
  if (!raw)
    return -1;
#ifdef _OPENMP
  int previous_threads = omp_get_max_threads();
  int threads = nthreads();
  if (threads < previous_threads)
    omp_set_num_threads(threads);
#endif
  raw->rawparams.max_raw_memory_mb = 512;
  raw->params.use_camera_wb = 1;
  raw->params.output_color = 1; // LibRaw uses 1 to select sRGB output.
  raw->params.output_bps = 8;
  libraw_processed_image_t *rgb = NULL;
  int r = -1;
  if (libraw_open_buffer(raw, (void *)d, n) != LIBRAW_SUCCESS ||
      (uint64_t)raw->sizes.raw_width * raw->sizes.raw_height > RAW_MAX_PIXELS ||
      (uint64_t)raw->sizes.width * raw->sizes.height > RAW_MAX_PIXELS || libraw_unpack(raw) != LIBRAW_SUCCESS ||
      libraw_dcraw_process(raw) != LIBRAW_SUCCESS)
    goto done;
  int err = LIBRAW_SUCCESS;
  rgb = libraw_dcraw_make_mem_image(raw, &err);
  if (!rgb || err || rgb->type != LIBRAW_IMAGE_BITMAP || rgb->bits != 8 || (rgb->colors != 3 && rgb->colors != 1))
    goto done;
  size_t pixels = (size_t)rgb->width * rgb->height;
  if (pixels > RAW_MAX_PIXELS || pixels * rgb->colors > rgb->data_size || img_alloc(out, rgb->width, rgb->height))
    goto done;
  const uint8_t *src = rgb->data;
  for (size_t i = 0; i < pixels; i++, src += rgb->colors) {
    uint8_t *p = out->p + 4 * i;
    p[0] = src[0], p[1] = rgb->colors == 1 ? src[0] : src[1], p[2] = rgb->colors == 1 ? src[0] : src[2], p[3] = 255;
  }
  r = 0;
done:
  if (rgb)
    libraw_dcraw_clear_mem(rgb);
  libraw_close(raw);
#ifdef _OPENMP
  if (threads < previous_threads)
    omp_set_num_threads(previous_threads);
#endif
  return r;
}
const rung rung_raw = {"libraw", BIT(RAW), 0, raw_dec, NULL};
#endif
