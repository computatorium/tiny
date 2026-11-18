#include "im.h"

#ifdef HAVE_HEIF
#include <libheif/heif.h>
#include <string.h>

int heif_available(int write) {
  return write ? heif_have_encoder_for_format(heif_compression_HEVC)
               : heif_have_decoder_for_format(heif_compression_HEVC);
}

static int heif_dec(const uint8_t *d, size_t n, int fmt, img *out) {
  (void)fmt;
  struct heif_context *ctx = heif_context_alloc();
  struct heif_image_handle *handle = NULL;
  struct heif_image *image = NULL;
  int result = -1;
  if (!ctx)
    return -1;
  heif_context_set_max_decoding_threads(ctx, nthreads());
  if (heif_context_read_from_memory_without_copy(ctx, d, n, NULL).code ||
      heif_context_get_primary_image_handle(ctx, &handle).code ||
      !img_size_ok(heif_image_handle_get_width(handle), heif_image_handle_get_height(handle)) ||
      heif_decode_image(handle, &image, heif_colorspace_RGB, heif_chroma_interleaved_RGBA, NULL).code)
    goto done;
  int w = heif_image_get_width(image, heif_channel_interleaved),
      h = heif_image_get_height(image, heif_channel_interleaved);
  int stride;
  const uint8_t *pixels = heif_image_get_plane_readonly(image, heif_channel_interleaved, &stride);
  if (pixels && img_size_ok(w, h) && stride >= w * 4 && (size_t)stride <= SIZE_MAX / (size_t)h &&
      !img_alloc(out, w, h)) {
    for (int y = 0; y < h; y++)
      memcpy(out->p + (size_t)y * w * 4, pixels + (size_t)y * stride, (size_t)w * 4);
    if (heif_image_is_premultiplied_alpha(image))
      im_unpremultiply(out);
    result = 0;
  }
done:
  if (image)
    heif_image_release(image);
  if (handle)
    heif_image_handle_release(handle);
  heif_context_free(ctx);
  return result;
}

static struct heif_error heif_write(struct heif_context *ctx, const void *bytes, size_t size, void *user) {
  (void)ctx;
  buf_put(user, bytes, size);
  return (struct heif_error){heif_error_Ok, heif_suberror_Unspecified, "Success"};
}

static int heif_enc(const img *im, int fmt, const wopt *o, buf *out) {
  (void)fmt;
  struct heif_context *ctx = heif_context_alloc();
  struct heif_encoder *enc = NULL;
  struct heif_image *image = NULL;
  struct heif_encoding_options *options = heif_encoding_options_alloc();
  struct heif_color_profile_nclx *profile = heif_nclx_color_profile_alloc();
  struct heif_writer writer = {1, heif_write};
  int result = -1, alpha = !(img_channels(im) % 2);
  if (!ctx || !options || !profile || heif_context_get_encoder_for_format(ctx, heif_compression_HEVC, &enc).code ||
      heif_image_create(im->w, im->h, heif_colorspace_RGB,
                        alpha ? heif_chroma_interleaved_RGBA : heif_chroma_interleaved_RGB, &image)
          .code ||
      heif_image_add_plane(image, heif_channel_interleaved, im->w, im->h, 8).code)
    goto done;
  int stride, nc = alpha ? 4 : 3;
  uint8_t *pixels = heif_image_get_plane(image, heif_channel_interleaved, &stride);
  if (!pixels || stride < im->w * nc || (size_t)stride > SIZE_MAX / (size_t)im->h)
    goto done;
  for (int y = 0; y < im->h; y++)
    pack_row(pixels + (size_t)y * stride, im->p + (size_t)y * im->w * 4, im->w, nc);
  profile->color_primaries = heif_color_primaries_ITU_R_BT_709_5;
  profile->transfer_characteristics = heif_transfer_characteristic_IEC_61966_2_1;
  profile->matrix_coefficients =
      o->lossless ? heif_matrix_coefficients_RGB_GBR : heif_matrix_coefficients_ITU_R_BT_709_5;
  profile->full_range_flag = 1;
  options->output_nclx_profile = profile;
  options->macOS_compatibility_workaround_no_nclx_profile = 0;
  if (o->lossless) {
    if (heif_encoder_set_lossless(enc, 1).code || heif_encoder_set_parameter(enc, "chroma", "444").code)
      goto done;
  } else if (heif_encoder_set_lossy_quality(enc, o->q < 0 ? 85 : o->q).code)
    goto done;
  if (!heif_context_encode_image(ctx, image, enc, options, NULL).code && !heif_context_write(ctx, &writer, out).code)
    result = 0;
done:
  if (enc)
    heif_encoder_release(enc);
  if (image)
    heif_image_release(image);
  if (options)
    heif_encoding_options_free(options);
  if (profile)
    heif_nclx_color_profile_free(profile);
  if (ctx)
    heif_context_free(ctx);
  return result;
}

const rung rung_heif = {"libheif", BIT(HEIC), BIT(HEIC), heif_dec, heif_enc};
#endif
