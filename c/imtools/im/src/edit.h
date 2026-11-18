#ifndef IM_EDIT_H
#define IM_EDIT_H
#include "im.h"
#include "palette.h"

#define IMTOOLS_BRUSH_SIZE_MIN 1
#define IMTOOLS_BRUSH_SIZE_MAX 1024
#define IMTOOLS_BLUR_RADIUS_MIN 1
#define IMTOOLS_BLUR_RADIUS_MAX 4096

#ifndef IMTOOLS_BRUSH_COLOR
#define IMTOOLS_BRUSH_COLOR 0xff3333ffu
#endif
#ifndef IMTOOLS_BRUSH_SIZE
#define IMTOOLS_BRUSH_SIZE 12
#endif
#ifndef IMTOOLS_BLUR_RADIUS
#define IMTOOLS_BLUR_RADIUS 12
#endif
#ifndef IMTOOLS_REDACT_COLOR
#define IMTOOLS_REDACT_COLOR 0x000000ffu
#endif
#ifndef IMTOOLS_EDIT_HISTORY
#define IMTOOLS_EDIT_HISTORY 24
#endif
#ifndef IMTOOLS_EDIT_HISTORY_BYTES
#define IMTOOLS_EDIT_HISTORY_BYTES (128u * 1024 * 1024)
#endif

int im_edit_color(const char *text, uint32_t *rgba); // Hex RGB and RGBA accept an optional leading #.
// Edit operations return 1 on change, 0 for a no-op, or -1 on failure.
typedef enum { IM_BLUR_BOX, IM_BLUR_GAUSSIAN, IM_BLUR_MOTION, IM_BLUR_SURFACE, IM_BLUR_COUNT } im_blur_method;

const char *im_blur_name(im_blur_method method);
int im_blur_parse(const char *name);
int im_edit_blur(img *im, int x, int y, int w, int h, int radius);
int im_edit_blur_method(img *im, int x, int y, int w, int h, int radius, im_blur_method method);

// Read immutable pixels inside the image. Above radius 16 the brush uses bounded representative taps.
typedef const uint8_t *(*im_blur_read)(void *ctx, int x, int y);
enum { IM_BLUR_TILE_RADIUS_MAX = 16 };
// The caller supplies room for one image-aligned, edge-clipped 64×64 RGBA tile.
int im_blur_tile(uint8_t *out, int w, int h, int tx, int ty, int radius, im_blur_method method, im_blur_read read,
                 void *ctx);
void im_blur_pixel(uint8_t out[4], int width, int height, int x, int y, int radius, im_blur_method method,
                   im_blur_read read, void *ctx);
int im_edit_redact(img *im, int x, int y, int w, int h, uint32_t rgba);
// Brush coordinates start at the image edge, so pixel (i,j) is centered at (i+.5,j+.5).
int im_edit_stroke(img *im, double x0, double y0, double x1, double y1, int size, uint32_t rgba);
typedef int (*im_brush_span)(void *ctx, int y, int left, int right);
int im_edit_brush_spans(int w, int h, double x0, double y0, double x1, double y1, int size, im_brush_span fn,
                        void *ctx);
int im_edit_brush_pixel(uint8_t *dst, const uint8_t *base, uint32_t rgba);

typedef enum {
  IM_BRUSH_ROUND,
  IM_BRUSH_SOFT,
  IM_BRUSH_CHISEL,
  IM_BRUSH_SPRAY,
  IM_BRUSH_FLUID,
  IM_BRUSH_PENCIL,
  IM_BRUSH_MARKER,
  IM_BRUSH_ERASER,
  IM_BRUSH_VELOCITY,
  IM_BRUSH_DITHER,
  IM_BRUSH_BLUR,
  IM_BRUSH_RIBBON,
  IM_BRUSH_CHARCOAL,
  IM_BRUSH_CONFETTI,
  IM_BRUSH_COUNT
} im_brush_kind;

int im_dither_span(uint8_t *dst, const uint8_t *base, const uint8_t *mapped, int pixels, uint8_t opacity);
int im_blur_mix(uint8_t *dst, const uint8_t *base, const uint8_t filtered[4], uint8_t opacity);
int im_edit_blur_stroke(img *im, double x0, double y0, double x1, double y1, int size, uint8_t opacity, int radius,
                        im_blur_method method);
// A null palette selects the default adaptive palette sampled at the stroke start.
int im_edit_dither(img *im, double x0, double y0, double x1, double y1, int size, uint8_t opacity,
                   const im_palette *palette, im_dither method, int strength);

typedef enum { IM_BRUSH_FROM_BASE, IM_BRUSH_BUILD_UP, IM_BRUSH_ERASE, IM_BRUSH_MAX_COVERAGE } im_brush_mode;

typedef struct {
  im_brush_kind kind;
  int size, started;
  uint32_t rgba, seed, random, dab;
  double x, y, remaining, wet[3], flow, size_factor;
} im_brush;

// A null coverage pointer means every pixel in [left, right) has full coverage.
// For IM_BRUSH_MAX_COVERAGE, apply only coverage that exceeds the previous maximum for this stroke.
typedef int (*im_brush_paint)(void *ctx, int y, int left, int right, const uint8_t *coverage, uint32_t rgba,
                              im_brush_mode mode);

const char *im_brush_name(im_brush_kind kind);
int im_brush_parse(const char *name);
int im_brush_begin(im_brush *brush, im_brush_kind kind, int size, uint32_t rgba, uint32_t seed, double x, double y);
int im_brush_move(im_brush *brush, const img *im, double x, double y, im_brush_paint fn, void *ctx);
// Velocity, Ribbon, Charcoal and Confetti samples use a diameter fraction from 0 to 1.
int im_brush_sample(im_brush *brush, const img *im, double x, double y, double size_factor, im_brush_paint fn,
                    void *ctx);
int im_brush_pixel(uint8_t *dst, const uint8_t *base, uint32_t rgba, uint8_t coverage, im_brush_mode mode);
int im_edit_brush(img *im, double x0, double y0, double x1, double y1, im_brush_kind kind, int size, uint32_t rgba,
                  uint32_t seed);

#endif
