#include "im.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#if defined(HAVE_TURBOJPEG) || defined(HAVE_WEBP) || defined(HAVE_AVIF) || defined(HAVE_JXL)
static int quality(const wopt *o, int def) { return o->q < 0 ? def : o->q > 100 ? 100 : o->q; }
#endif

#ifdef HAVE_TURBOJPEG
#include <turbojpeg.h>
static int tj_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  (void)fmt;
  if (n > ULONG_MAX)
    return -1;
  tjhandle h = tjInitDecompress();
  int w, ht, ss, cs, r = -1;
  if (h && !tjDecompressHeader3(h, d, (unsigned long)n, &w, &ht, &ss, &cs) && !img_alloc(o, w, ht)) {
    int cmyk = cs == TJCS_CMYK || cs == TJCS_YCCK;
    int status = tjDecompress2(h, d, (unsigned long)n, o->p, w, 0, ht, cmyk ? TJPF_CMYK : TJPF_RGBA, 0);
    r = status && tjGetErrorCode(h) != TJERR_WARNING ? -1 : 0;
    if (r) {
      free(o->p);
    } else if (cmyk) {
      // Adobe CMYK JPEG uses inverted ink coverage for the unprofiled RGB conversion.
      size_t len;
      unsigned invert = jpeg_app_data(d, n, 0xee, "Adobe", 5, &len) && len >= 7 ? 0 : 255;
      for (size_t i = 0, count = (size_t)w * ht * 4; i < count; i += 4) {
        uint8_t *p = o->p + i;
        unsigned k = p[3] ^ invert;
        for (int c = 0; c < 3; c++)
          p[c] = (uint8_t)(((p[c] ^ invert) * k + 127) / 255);
        p[3] = 255;
      }
    }
  }
  if (h)
    tjDestroy(h);
  return r;
}
static int tj_enc(const img *im, int fmt, const wopt *o, buf *out) {
  (void)fmt;
  tjhandle h = tjInitCompress();
  unsigned char *jpg = NULL;
  unsigned long size = 0;
  int q = quality(o, 85), samp = TJSAMP_GRAY;
  // JPEG needs only the first non-gray pixel to choose color subsampling.
  for (size_t i = 0, count = (size_t)im->w * im->h * 4; i < count; i += 4) {
    const uint8_t *pixel = im->p + i;
    if (pixel[0] != pixel[1] || pixel[1] != pixel[2]) {
      samp = q >= 90 ? TJSAMP_444 : TJSAMP_420;
      break;
    }
  }
  int r = !h || tjCompress2(h, im->p, im->w, 0, im->h, TJPF_RGBA, &jpg, &size, samp, q,
                            o->effort >= 7 ? TJFLAG_PROGRESSIVE : 0)
              ? -1
              : 0;
  if (!r)
    buf_put(out, jpg, size);
  tjFree(jpg);
  if (h)
    tjDestroy(h);
  return r;
}
const rung rung_turbojpeg = {"turbojpeg", BIT(JPG), BIT(JPG), tj_dec, tj_enc};
#endif

#ifdef HAVE_WEBP
#include <webp/decode.h>
#ifdef HAVE_WEBP_DEMUX
#include <webp/demux.h>
#endif
#include <webp/encode.h>
static int webp_dec_static(const uint8_t *d, size_t n, const WebPBitstreamFeatures *features, const img *out) {
  size_t size = (size_t)out->w * out->h * 4;
  int stride = out->w * 4;
  // libwebp can overlap reconstruction with entropy decoding for large lossy frames.
  if (features->format == 1 && size >= 4u * 1024 * 1024 && nthreads() > 1) {
    WebPDecoderConfig config;
    if (WebPInitDecoderConfig(&config)) {
      config.output.colorspace = MODE_RGBA;
      config.output.is_external_memory = 1;
      config.output.u.RGBA = (WebPRGBABuffer){out->p, stride, size};
      config.options.use_threads = 1;
      VP8StatusCode status = WebPDecode(d, n, &config);
      WebPFreeDecBuffer(&config.output);
      if (status != VP8_STATUS_OUT_OF_MEMORY)
        return status == VP8_STATUS_OK;
    }
  }
  return WebPDecodeRGBAInto(d, n, out->p, size, stride) != NULL;
}

static int webp_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  (void)fmt;
  WebPBitstreamFeatures features;
  if (WebPGetFeatures(d, n, &features) != VP8_STATUS_OK)
    return -1;
#ifndef HAVE_WEBP_DEMUX
  if (features.has_animation)
    return -1;
#endif
  int w = features.width, h = features.height;
  if (img_alloc(o, w, h))
    return -1;
  int ok = 0;
  if (features.has_animation) {
#ifdef HAVE_WEBP_DEMUX
    WebPData data = {d, n};
    WebPAnimDecoder *dec = WebPAnimDecoderNew(&data, NULL);
    WebPAnimInfo info;
    uint8_t *frame;
    int timestamp;
    ok = dec && WebPAnimDecoderGetInfo(dec, &info) && info.canvas_width == (uint32_t)w &&
         info.canvas_height == (uint32_t)h && WebPAnimDecoderGetNext(dec, &frame, &timestamp);
    if (ok)
      memcpy(o->p, frame, (size_t)w * h * 4);
    WebPAnimDecoderDelete(dec);
#endif
  } else
    ok = webp_dec_static(d, n, &features, o);
  if (ok)
    return 0;
  free(o->p);
  return -1;
}
static int webp_write(const uint8_t *d, size_t n, const WebPPicture *p) {
  buf_put(p->custom_ptr, d, n);
  return 1;
}
static int webp_enc(const img *im, int fmt, const wopt *o, buf *out) {
  (void)fmt;
  WebPConfig c;
  WebPPicture p;
  if (!WebPConfigInit(&c) || !WebPPictureInit(&p))
    return -1;
  if (o->lossless) {
    if (!WebPConfigLosslessPreset(&c, o->effort < 0 ? 6 : o->effort))
      return -1;
    c.exact = 1; // Preserve the RGB values of fully transparent pixels.
  } else {
    c.quality = (float)quality(o, 82);
    if (o->effort >= 0)
      c.method = o->effort * 6 / 9;
  }
  c.thread_level = nthreads() > 1;
  p.use_argb = o->lossless, p.width = im->w, p.height = im->h, p.writer = webp_write, p.custom_ptr = out;
  int ok = WebPPictureImportRGBA(&p, im->p, im->w * 4) && WebPEncode(&c, &p);
  WebPPictureFree(&p);
  return ok ? 0 : -1;
}
const rung rung_webp = {"libwebp", BIT(WEBP), BIT(WEBP), webp_dec, webp_enc};
#endif

#ifdef HAVE_AVIF
#include <avif/avif.h>
int avif_available(int write) {
  return avifCodecName(AVIF_CODEC_CHOICE_AUTO, write ? AVIF_CODEC_FLAG_CAN_ENCODE : AVIF_CODEC_FLAG_CAN_DECODE) != NULL;
}

static int avif_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  (void)fmt;
  avifDecoder *dec = avifDecoderCreate();
  if (!dec)
    return -1;
  dec->maxThreads = nthreads();
  dec->strictFlags = AVIF_STRICT_DISABLED;
  dec->ignoreExif = dec->ignoreXMP = AVIF_TRUE;
  int r = -1;
  if (avifDecoderSetIOMemory(dec, d, n) != AVIF_RESULT_OK || avifDecoderParse(dec) != AVIF_RESULT_OK)
    goto done;
  const avifImage *a = dec->image;
  if (!img_size_ok((int)a->width, (int)a->height) || avifDecoderNextImage(dec) != AVIF_RESULT_OK ||
      img_alloc(o, (int)a->width, (int)a->height))
    goto done;
  avifRGBImage rgb;
  avifRGBImageSetDefaults(&rgb, a);
  rgb.format = AVIF_RGB_FORMAT_RGBA, rgb.depth = 8, rgb.pixels = o->p, rgb.rowBytes = (uint32_t)o->w * 4;
#if AVIF_VERSION_MAJOR >= 1
  rgb.maxThreads = dec->maxThreads;
#endif
  if (avifImageYUVToRGB(a, &rgb) != AVIF_RESULT_OK)
    goto done;
  // HEIF item properties transform the decoded raster in crop, rotate, mirror order.
  if (a->transformFlags & AVIF_TRANSFORM_CLAP) {
    avifCropRect rect;
#if AVIF_VERSION >= 1020000
    int valid = avifCropRectFromCleanApertureBox(&rect, &a->clap, a->width, a->height, &dec->diag);
#else
    int valid =
        avifCropRectConvertCleanApertureBox(&rect, &a->clap, a->width, a->height, AVIF_PIXEL_FORMAT_YUV444, &dec->diag);
#endif
    if (!valid || im_crop(o, (int)rect.x, (int)rect.y, (int)rect.width, (int)rect.height))
      goto done;
  }
  if ((a->transformFlags & AVIF_TRANSFORM_IROT) && im_rotate(o, -90 * a->irot.angle))
    goto done;
  if (a->transformFlags & AVIF_TRANSFORM_IMIR)
#if AVIF_VERSION_MAJOR >= 1
    im_flip(o, a->imir.axis == 0);
#else
    im_flip(o, a->imir.mode == 0);
#endif
  r = 0;
done:
  if (r)
    free(o->p);
  avifDecoderDestroy(dec);
  return r;
}
static int avif_enc(const img *im, int fmt, const wopt *o, buf *out) {
  (void)fmt;
  int channels = img_channels(im);
  avifPixelFormat yuv = channels < 3  ? AVIF_PIXEL_FORMAT_YUV400
                        : o->lossless ? AVIF_PIXEL_FORMAT_YUV444
                                      : AVIF_PIXEL_FORMAT_YUV420;
  avifImage *a = avifImageCreate((uint32_t)im->w, (uint32_t)im->h, 8, yuv);
  avifEncoder *e = avifEncoderCreate();
  avifRWData data = AVIF_DATA_EMPTY;
  int r = -1;
  if (a && e) {
    if (o->lossless) {
      a->yuvRange = AVIF_RANGE_FULL;
      if (yuv == AVIF_PIXEL_FORMAT_YUV444)
        a->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_IDENTITY;
    }
    avifRGBImage rgb;
    avifRGBImageSetDefaults(&rgb, a);
    rgb.format = AVIF_RGB_FORMAT_RGBA, rgb.pixels = im->p, rgb.rowBytes = (uint32_t)im->w * 4,
    rgb.ignoreAlpha = channels % 2;
    e->maxThreads = nthreads(), e->speed = o->effort < 0 ? 6 : 10 - o->effort;
    int q = o->lossless ? 100 : quality(o, 70);
#if AVIF_VERSION_MAJOR >= 1
    e->quality = e->qualityAlpha = q;
#else
    e->minQuantizer = e->maxQuantizer = e->minQuantizerAlpha = e->maxQuantizerAlpha = (100 - q) * 63 / 100;
#endif
    if (o->lossless && avifCodecName(AVIF_CODEC_CHOICE_AOM, AVIF_CODEC_FLAG_CAN_ENCODE))
      e->codecChoice = AVIF_CODEC_CHOICE_AOM;
    if (avifImageRGBToYUV(a, &rgb) == AVIF_RESULT_OK && avifEncoderWrite(e, a, &data) == AVIF_RESULT_OK)
      buf_put(out, data.data, data.size), r = 0;
  }
  avifRWDataFree(&data);
  if (e)
    avifEncoderDestroy(e);
  if (a)
    avifImageDestroy(a);
  return r;
}
const rung rung_avif = {"libavif", BIT(AVIF), BIT(AVIF), avif_dec, avif_enc};
#endif

#ifdef HAVE_JXL
#include <jxl/decode.h>
#include <jxl/encode.h>
#include "../../../common/jxl_quality.h"
#ifdef HAVE_JXL_THREADS
#include <jxl/thread_parallel_runner.h>
#define RUNNER(obj, set)                                                                                               \
  void *run = nthreads() > 1 ? JxlThreadParallelRunnerCreate(NULL, (size_t)nthreads()) : NULL;                         \
  if (run)                                                                                                             \
  set(obj, JxlThreadParallelRunner, run)
#define RUNNER_FREE()                                                                                                  \
  if (run)                                                                                                             \
  JxlThreadParallelRunnerDestroy(run)
#else
#define RUNNER(obj, set) (void)0
#define RUNNER_FREE() (void)0
#endif
static int jxl_dec(const uint8_t *d, size_t n, int fmt, img *o) {
  (void)fmt;
  JxlDecoder *dec = JxlDecoderCreate(NULL);
  if (!dec)
    return -1;
  RUNNER(dec, JxlDecoderSetParallelRunner);
  JxlPixelFormat pf = {4, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0};
  JxlBasicInfo info;
  int r = -1;
  o->p = NULL;
  if (JxlDecoderSetUnpremultiplyAlpha(dec, JXL_TRUE) == JXL_DEC_SUCCESS &&
      JxlDecoderSubscribeEvents(dec, JXL_DEC_BASIC_INFO | JXL_DEC_FULL_IMAGE) == JXL_DEC_SUCCESS &&
      JxlDecoderSetInput(dec, d, n) == JXL_DEC_SUCCESS) {
    JxlDecoderCloseInput(dec);
    for (int done = 0; !done;) {
      switch (JxlDecoderProcessInput(dec)) {
      case JXL_DEC_BASIC_INFO:
        done = JxlDecoderGetBasicInfo(dec, &info) != JXL_DEC_SUCCESS || img_alloc(o, (int)info.xsize, (int)info.ysize);
        break;
      case JXL_DEC_NEED_IMAGE_OUT_BUFFER:
        done = JxlDecoderSetImageOutBuffer(dec, &pf, o->p, (size_t)o->w * o->h * 4) != JXL_DEC_SUCCESS;
        break;
      case JXL_DEC_FULL_IMAGE:
        r = 0, done = 1;
        break; // Stop after the first complete animation frame.
      default:
        done = 1;
      }
    }
  }
  if (r)
    free(o->p);
  RUNNER_FREE();
  JxlDecoderDestroy(dec);
  return r;
}
static int jxl_enc(const img *im, int fmt, const wopt *o, buf *out) {
  (void)fmt;
  JxlEncoder *e = JxlEncoderCreate(NULL);
  if (!e)
    return -1;
  RUNNER(e, JxlEncoderSetParallelRunner);
  int nc = img_channels(im), r = -1;
  int q = quality(o, 90), lossless = o->lossless || q == 100;
  size_t rb = (size_t)im->w * nc;
  uint8_t *px = nc == 4 ? im->p : malloc(rb * im->h);
  if (px != im->p && px)
    for (int y = 0; y < im->h; y++)
      pack_row(px + rb * y, im->p + (size_t)y * im->w * 4, im->w, nc);
  JxlBasicInfo bi;
  JxlEncoderInitBasicInfo(&bi);
  bi.xsize = (uint32_t)im->w, bi.ysize = (uint32_t)im->h, bi.bits_per_sample = 8,
  bi.num_color_channels = nc < 3 ? 1 : 3;
  bi.alpha_bits = nc % 2 ? 0 : 8, bi.num_extra_channels = nc % 2 ? 0 : 1, bi.uses_original_profile = lossless;
  JxlColorEncoding ce;
  JxlColorEncodingSetToSRGB(&ce, nc < 3);
  JxlPixelFormat pf = {(uint32_t)nc, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0};
  JxlEncoderFrameSettings *fs = px ? JxlEncoderFrameSettingsCreate(e, NULL) : NULL;
  if (fs && JxlEncoderSetBasicInfo(e, &bi) == JXL_ENC_SUCCESS &&
      JxlEncoderSetColorEncoding(e, &ce) == JXL_ENC_SUCCESS &&
      (lossless ? JxlEncoderSetFrameLossless(fs, JXL_TRUE)
                : JxlEncoderSetFrameDistance(fs, JxlEncoderDistanceFromQuality((float)q))) == JXL_ENC_SUCCESS &&
#if JPEGXL_NUMERIC_VERSION >= JPEGXL_COMPUTE_NUMERIC_VERSION(0, 9, 0)
      // At very low quality, libjxl's color downsampling also downsamples alpha.
      (lossless || !bi.alpha_bits ||
       (JxlEncoderSetExtraChannelDistance(fs, 0, 0) == JXL_ENC_SUCCESS &&
        JxlEncoderFrameSettingsSetOption(fs, JXL_ENC_FRAME_SETTING_RESAMPLING, 1) == JXL_ENC_SUCCESS)) &&
#endif
      (o->effort < 0 || JxlEncoderFrameSettingsSetOption(fs, JXL_ENC_FRAME_SETTING_EFFORT,
                                                         o->effort < 1 ? 1 : o->effort) == JXL_ENC_SUCCESS) &&
      JxlEncoderAddImageFrame(fs, &pf, px, rb * im->h) == JXL_ENC_SUCCESS) {
    JxlEncoderCloseInput(e);
    JxlEncoderStatus st = JXL_ENC_NEED_MORE_OUTPUT;
    while (st == JXL_ENC_NEED_MORE_OUTPUT) {
      uint8_t *next = buf_room(out, 1 << 16);
      size_t avail = out->cap - out->n;
      st = JxlEncoderProcessOutput(e, &next, &avail);
      out->n = (size_t)(next - out->p);
    }
    r = st == JXL_ENC_SUCCESS ? 0 : -1;
  }
  if (px != im->p)
    free(px);
  RUNNER_FREE();
  JxlEncoderDestroy(e);
  return r;
}
const rung rung_jxl = {"libjxl", BIT(JXL), BIT(JXL), jxl_dec, jxl_enc};
#endif

typedef int libs_not_empty; // ISO C requires a declaration when all optional codecs are disabled.
