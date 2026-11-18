#ifndef VIEW_COLOR_MENU_H
#define VIEW_COLOR_MENU_H

#include "../palette.h"
#include "paint_palette.h"

enum {
  K_QUANTIZE = 0x110100,
  K_DITHER,
  K_COLOR_ADAPTIVE,
  K_COLOR_PAINT,
  K_COLOR_COUNT_BASE,
  K_COLOR_QUANTIZER_BASE = K_COLOR_COUNT_BASE + 257,
  K_COLOR_DITHER_BASE = K_COLOR_QUANTIZER_BASE + IM_QUANT_COUNT,
  K_COLOR_STRENGTH_BASE = K_COLOR_DITHER_BASE + IM_DITHER_COUNT
};

int color_menu_set(int key, char *status, size_t cap);
void color_menu_config(const char *key, const char *value);
int color_menu_checked(int key);
int color_menu_count(void);
int color_menu_strength(void);
im_dither color_menu_method(void);
typedef struct {
  im_palette palette;
  int colors, strength;
  im_quantizer quantizer;
  im_dither method;
} ColorMenuOptions;

int color_menu_snapshot(ColorMenuOptions *options, const ViewPalette *paint, int dither);
const char *color_menu_brush(ColorMenuOptions *options, const ViewPalette *paint, const img *im, int x, int y);
int color_menu_build(const img *im, const ColorMenuOptions *options, im_palette *palette, const atomic_int *cancel);

#endif
