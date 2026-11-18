#ifndef IM_PALETTE_H
#define IM_PALETTE_H

#include "im.h"
#include <stdatomic.h>
#include <stdbool.h>

typedef struct {
  int count;
  uint8_t rgb[256][3];
} im_palette;

typedef enum { IM_QUANT_MEDIAN, IM_QUANT_WU, IM_QUANT_KMEANS, IM_QUANT_POPULARITY, IM_QUANT_COUNT } im_quantizer;

typedef enum {
  IM_DITHER_NONE,
  IM_DITHER_BAYER2,
  IM_DITHER_BAYER4,
  IM_DITHER_BAYER8,
  IM_DITHER_RANDOM,
  IM_DITHER_FS,
  IM_DITHER_ATKINSON,
  IM_DITHER_JJN,
  IM_DITHER_STUCKI,
  IM_DITHER_BURKES,
  IM_DITHER_SIERRA,
  IM_DITHER_SIERRA2,
  IM_DITHER_SIERRA_LITE,
  IM_DITHER_COUNT
} im_dither;

extern const char *const im_quantizer_names[IM_QUANT_COUNT];
extern const char *const im_dither_names[IM_DITHER_COUNT];
int im_quantizer_parse(const char *name);
int im_dither_parse(const char *name);
int im_palette_from_rgba(im_palette *palette, const uint32_t *rgba, int count);
int im_palette_named(const char *name, im_palette *palette);
int im_palette_build(const img *im, im_palette *palette, int colors, im_quantizer method);
int im_brush_palette(const img *im, im_palette *palette, int colors, im_quantizer method, int start_x, int start_y);
enum { IM_PALETTE_BINS = 32 * 32 * 32 };
// Populate the 5-bit RGB lookup for bins occupied by pixels with alpha >= min_alpha.
int im_palette_indexed(const img *im, im_palette *palette, int colors, int min_alpha, uint8_t indices[IM_PALETTE_BINS]);
int im_palette_apply(img *im, const im_palette *palette, im_dither method, int strength);
enum { IM_DITHER_TILE_EDGE = 64 };
// Anchor ordered and random patterns to the tile's image coordinates (x, y).
// Error diffusion stays within the tile. Failure leaves the tile untouched.
bool im_palette_apply_at(img *im, const im_palette *palette, im_dither method, int strength, int x, int y);

// The caller discards a partially remapped image when an interruptible apply fails.
int im_palette_build_interruptible(const img *im, im_palette *palette, int colors, im_quantizer method,
                                   const atomic_int *cancel);
int im_palette_apply_interruptible(img *im, const im_palette *palette, im_dither method, int strength,
                                   const atomic_int *cancel);

static inline int im_palette_canceled(const atomic_int *cancel) {
  return cancel && atomic_load_explicit(cancel, memory_order_relaxed);
}

#endif
