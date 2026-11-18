#ifndef IM_H
#define IM_H
#include "../../common/image_formats.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

static inline int im_path_separator(char c) {
#ifdef _WIN32
  return c == '/' || c == '\\';
#else
  return c == '/';
#endif
}

static inline const char *im_basename(const char *path) {
  const char *base = path;
  for (; *path; path++)
    if (im_path_separator(*path))
      base = path + 1;
  return base;
}

static inline uint8_t im_luma(const uint8_t *p) { return (uint8_t)((77 * p[0] + 150 * p[1] + 29 * p[2] + 128) >> 8); }

typedef struct {
  int w, h;
  uint8_t *p;
} img; // Pixels use packed 8-bit RGBA in row order.
typedef struct {
  uint8_t *p;
  size_t n, cap;
} buf;
typedef struct {
  int q, lossless, effort;
} wopt; // Quality ranges from 0 to 100 and effort from 0 to 9, with -1 selecting the codec default.

#define IM_FORMAT_ID(id, ext, mime) id = IMTOOLS_FMT_##id,
enum { IMTOOLS_IMAGE_FORMATS(IM_FORMAT_ID) NFMT = IMTOOLS_FMT_COUNT };
#undef IM_FORMAT_ID
_Static_assert(NFMT < 32, "format masks require fewer than 32 formats");
#define BIT(f) (1u << (f))
#define ALLFMT (BIT(NFMT) - 1)
#define SVG_INPUT_LIMIT (8u * 1024u * 1024u)
#define JP2_INPUT_LIMIT (128u * 1024u * 1024u)
#define PDF_INPUT_LIMIT (64u * 1024u * 1024u)
#define RAW_INPUT_LIMIT (256u * 1024u * 1024u)
#define RAW_MAX_PIXELS (64u * 1024u * 1024u)
#define EXR_INPUT_LIMIT (128u * 1024u * 1024u)

// Each backend advertises formats with BIT(fmt) masks and returns zero on success.
typedef struct {
  const char *name;
  unsigned rd, wr;
  int (*dec)(const uint8_t *d, size_t n, int fmt, img *out);
  int (*enc)(const img *im, int fmt, const wopt *o, buf *out);
} rung;

#define fmt_names imtools_format_ext
int fmt_from_name(const char *name);
int fmt_from_ext(const char *path);
int fmt_sniff(const uint8_t *d, size_t n);
#ifdef __APPLE__
int bmff_has_premultiplied_item(const uint8_t *d, size_t n);
#endif
const uint8_t *jpeg_app_data(const uint8_t *d, size_t n, unsigned marker, const char *prefix, size_t prefix_len,
                             size_t *payload_len);
int im_can_read(int fmt);
int im_can_write(int fmt);
int im_decode(const uint8_t *d, size_t n, int fmt, img *out, const char **by);
int im_encode(const img *im, int fmt, const wopt *o, buf *out, const char **by);
void print_format(FILE *f, int fmt);
void print_ladder(FILE *f);
int im_load_file(const char *path, img *im, size_t *bytes, const char **by);
int im_load_preview(const char *path,
                    img *im); // Thumbnail decoding enforces tighter limits and suppresses diagnostics.
int img_size_ok(int w, int h);
int img_alloc(img *im, int w, int h);
int img_channels(const img *im); // The count distinguishes gray, gray with alpha, RGB and RGBA in that order.
void pack_row(uint8_t *dst, const uint8_t *rgba, int w, int nc);
void unpack_pixels(uint8_t *rgba, const uint8_t *src, size_t count, int channels);
void buf_put(buf *b, const void *p, size_t n);
uint8_t *buf_try_room(buf *b, size_t n); // Failure returns NULL and leaves the buffer intact.
uint8_t *buf_room(buf *b, size_t n);     // Returns space for n more bytes or exits on allocation failure.

int png_dec(const uint8_t *d, size_t n, img *o);
int png_enc(const img *im, int effort, buf *o);
int bmp_dec(const uint8_t *d, size_t n, img *o);
int bmp_enc(const img *im, buf *o);
int pnm_dec(const uint8_t *d, size_t n, img *o);
int pnm_enc(const img *im, int fmt, buf *o);
int qoi_dec(const uint8_t *d, size_t n, img *o);
int qoi_enc(const img *im, buf *o);
int tga_dec(const uint8_t *d, size_t n, img *o);
int tga_enc(const img *im, buf *o);
int gif_dec(const uint8_t *d, size_t n, img *o);
int ico_dec(const uint8_t *d, size_t n, img *o);
int ico_enc(const img *im, buf *o);
int icns_dec(const uint8_t *d, size_t n, img *o);
int icns_enc(const img *im, buf *o);
int psd_dec(const uint8_t *d, size_t n, img *o);
int psd_enc(const img *im, buf *o);
int hdr_dec(const uint8_t *d, size_t n, img *o);
int hdr_enc(const img *im, buf *o);
extern const char *const deflate_name;
int im_zinflate(const uint8_t *src, size_t size, uint8_t *dst, size_t dst_size);

#ifndef _WIN32
extern unsigned im_create_mode;
#endif
extern int im_threads; // Zero selects the available CPU count.
int nthreads(void);    // A parallel worker sees only its share of the thread budget.
void par(int n, void (*fn)(void *ctx, int lo, int hi), void *ctx);
// File jobs can use their share of the thread budget for nested work.
void par_jobs(int n, void (*fn)(void *ctx, int lo, int hi), void *ctx);
int im_resize(img *im, int w, int h);
// Sample only the requested rectangle in the virtual resized image.
int im_resize_region(img *im, int64_t full_w, int64_t full_h, int64_t x, int64_t y, int w, int h);
int im_crop(img *im, int x, int y, int w, int h);
int im_crop_copy(const img *src, img *dst, int x, int y, int w, int h);
int im_orient(img *im, int orientation);
int im_rotate(img *im, int deg); // Positive degrees rotate clockwise.
int im_rotate90_copy(const img *src, img *dst, int clockwise);
void im_flip(img *im, int vertical);
void im_gray(img *im);
void im_adjust(img *im, double bright, double contrast, double gamma);
void im_unpremultiply(img *im);
double im_psnr(const img *a, const img *b, int *maxdiff);

int view_paths(char **paths, int n, int terminal, int siblings);
#ifdef _WIN32
int view_win32_open(void);
#endif
int view_tui(void);
int view(char **paths, int n, int terminal, int first);
int view_terminal(char **paths, int n, int current, img loaded); // Takes ownership of the decoded image.
#endif
