#include "../../../common/settings_write.h"
#include "color_menu.h"
#include "menu.h"

static int source = K_COLOR_ADAPTIVE;
static int colors = 16;
static im_quantizer quantizer = IM_QUANT_MEDIAN;
static im_dither method = IM_DITHER_FS;
static int strength = 100;
int color_menu_count(void) { return colors; }
int color_menu_strength(void) { return strength; }
im_dither color_menu_method(void) { return method; }

void color_menu_config(const char *key, const char *value) {
  if (!strcmp(key, "im.color_source")) {
    if (!strcmp(value, "adaptive"))
      source = K_COLOR_ADAPTIVE;
    else if (!strcmp(value, "paint"))
      source = K_COLOR_PAINT;
  } else if (!strcmp(key, "im.color_count"))
    colors = imtools_config_int(value, 2, 256, colors);
  else if (!strcmp(key, "im.quantizer")) {
    int q = im_quantizer_parse(value);
    if (q >= 0)
      quantizer = (im_quantizer)q;
  } else if (!strcmp(key, "im.dither")) {
    int d = im_dither_parse(value);
    if (d >= 0)
      method = (im_dither)d;
  } else if (!strcmp(key, "im.dither_strength"))
    strength = imtools_config_int(value, 0, 100, strength);
}

int color_menu_set(int key, char *status, size_t cap) {
  if (key < K_COLOR_ADAPTIVE || key > K_COLOR_STRENGTH_BASE + 100)
    return 0;
  const struct view_menu_item *item = view_menu_find(key);
  if (!item)
    return 0;

  const char *setting, *pref, *value;
  char number[16];
  if (key >= K_COLOR_STRENGTH_BASE) {
    strength = key - K_COLOR_STRENGTH_BASE;
    setting = "Dither strength";
    pref = "im.dither_strength";
    snprintf(number, sizeof number, "%d", strength);
    value = number;
  } else if (key >= K_COLOR_DITHER_BASE) {
    method = (im_dither)(key - K_COLOR_DITHER_BASE);
    setting = "Dither method";
    pref = "im.dither";
    value = im_dither_names[method];
  } else if (key >= K_COLOR_QUANTIZER_BASE) {
    quantizer = (im_quantizer)(key - K_COLOR_QUANTIZER_BASE);
    setting = "Adaptive quantizer";
    pref = "im.quantizer";
    value = im_quantizer_names[quantizer];
  } else if (key >= K_COLOR_COUNT_BASE) {
    colors = key - K_COLOR_COUNT_BASE;
    setting = "Adaptive color count";
    pref = "im.color_count";
    snprintf(number, sizeof number, "%d", colors);
    value = number;
  } else {
    source = key;
    setting = "Image palette";
    pref = "im.color_source";
    value = source == K_COLOR_PAINT ? "paint" : "adaptive";
  }
  const char *error = imtools_save_preference(pref, value);
  if (error)
    snprintf(status, cap, "%s", error);
  else
    snprintf(status, cap, "%s set to %s", setting, item->label);
  return 1;
}

int color_menu_checked(int key) {
  return key == source || key == K_COLOR_COUNT_BASE + colors || key == K_COLOR_QUANTIZER_BASE + (int)quantizer ||
         key == K_COLOR_DITHER_BASE + (int)method || key == K_COLOR_STRENGTH_BASE + strength;
}

int color_menu_snapshot(ColorMenuOptions *options, const ViewPalette *paint, int dither) {
  *options = (ColorMenuOptions){
      .colors = colors, .strength = strength, .quantizer = quantizer, .method = dither ? method : IM_DITHER_NONE};
  if (source == K_COLOR_PAINT)
    return paint ? im_palette_from_rgba(&options->palette, paint->colors, paint->count) : -1;
  return 0;
}

int color_menu_build(const img *im, const ColorMenuOptions *options, im_palette *palette, const atomic_int *cancel) {
  if (!options->palette.count)
    return im_palette_build_interruptible(im, palette, options->colors, options->quantizer, cancel);
  *palette = options->palette;
  return 0;
}

const char *color_menu_brush(ColorMenuOptions *options, const ViewPalette *paint, const img *im, int x, int y) {
  if (color_menu_snapshot(options, paint, 1))
    return "Choose a paint palette with at least one color";
  if (!options->palette.count && im_brush_palette(im, &options->palette, options->colors, options->quantizer, x, y))
    return "Could not prepare the dither palette";
  return NULL;
}
