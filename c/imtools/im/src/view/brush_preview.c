#include "brush_preview.h"
#include "../edit.h"
#include "theme.h"
#include "view.h"
#include "color_menu.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  int w, h, diameter, method, amount, cell;
  uint32_t rgba, bg;
  uint32_t *pixels;
} BrushPreview;
static BrushPreview cached[2][IM_BRUSH_COUNT];

static int preview_coverage(void *context, int y, int left, int right, const uint8_t *coverage, uint32_t rgba,
                            im_brush_mode mode) {
  (void)rgba;
  (void)mode;
  img *image = context;
  for (int x = left; x < right; x++) {
    uint8_t *alpha = image->p + ((size_t)y * image->w + x) * 4 + 3;
    uint8_t value = coverage ? coverage[x - left] : 255;
    if (*alpha < value)
      *alpha = value;
  }
  return 1;
}
static void velocity_preview(img *image, double x0, double y0, double x1, double y1, int diameter, uint32_t rgba) {
  im_brush brush;
  im_brush_begin(&brush, IM_BRUSH_VELOCITY, diameter, rgba, 0, x0, y0);
  size_t count = (size_t)image->w * image->h;
  for (size_t i = 0; i < count; i++)
    image->p[4 * i + 3] = 0;
  for (int i = 0; i <= 12; i++) {
    double t = i / 12., pressure = .15 + .85 * sin(t * 3.141592653589793);
    im_brush_sample(&brush, image, x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, pressure, preview_coverage, image);
  }
  for (size_t i = 0; i < count; i++) {
    uint8_t *p = image->p + 4 * i;
    uint8_t coverage = p[3];
    p[3] = 255;
    im_brush_pixel(p, p, rgba, coverage, IM_BRUSH_FROM_BASE);
  }
}

static void preview(uint32_t *out, int stride, int x, int y, int w, int h, int kind, int size, uint32_t rgba,
                    uint32_t bg, double scale, int tip) {
  if (!out || x < 0 || y < 0 || w < 1 || h < 1 || x > stride - w || w > 2048 || h > 512 ||
      (unsigned)kind >= IM_BRUSH_COUNT || !isfinite(scale) || scale <= 0)
    return;
  int limit = (int)fmax(1, fmin(h - 2., w - 2.));
  int diameter = (int)round(fmin(limit, fmax(1, size * scale)));
  int method = kind == IM_BRUSH_BLUR ? view_blur_method() : kind == IM_BRUSH_DITHER ? (int)color_menu_method() : 0;
  int amount = kind == IM_BRUSH_BLUR     ? (int)fmin(limit, view_blur_radius() * scale)
               : kind == IM_BRUSH_DITHER ? color_menu_strength()
                                         : 0;
  int cell = (int)fmax(2, round(3 * scale));
  BrushPreview *cache = &cached[tip][kind];
  if (!cache->pixels || cache->w != w || cache->h != h || cache->rgba != rgba || cache->bg != bg ||
      cache->diameter != diameter || cache->method != method || cache->amount != amount || cache->cell != cell) {
    img image;
    if (img_alloc(&image, w, h))
      return;
    size_t count = (size_t)w * h;
    uint32_t *pixels = realloc(cache->pixels, count * sizeof *pixels);
    if (!pixels) {
      free(image.p);
      return;
    }
    *cache = (BrushPreview){w, h, diameter, method, amount, cell, rgba, bg, pixels};
    uint32_t ink = view_theme_text_on(bg, rgba >> 8);
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++) {
        uint32_t c = bg;
        if (kind == IM_BRUSH_ERASER)
          c = view_theme_mix(bg, ink, 42);
        else if (kind == IM_BRUSH_BLUR)
          c = view_theme_mix(bg, ink, ((i + j / 2) / cell) % 2 ? 80 : 9);
        else if (kind == IM_BRUSH_DITHER)
          c = view_theme_mix(bg, ink, 10 + 80 * i / w);
        uint8_t *p = image.p + ((size_t)j * w + i) * 4;
        p[0] = c >> 16;
        p[1] = c >> 8;
        p[2] = c;
        p[3] = 255;
      }
    double margin = fmin(w / 2., diameter * .55 + scale);
    double x0 = tip ? w * .5 : margin, x1 = tip ? x0 : w - margin;
    double y0 = h * (tip ? .5 : .6), y1 = h * (tip ? .5 : .4);
    if (kind == IM_BRUSH_DITHER) {
      im_palette p = {.count = 2, .rgb = {{bg >> 16, bg >> 8, bg}, {ink >> 16, ink >> 8, ink}}};
      im_edit_dither(&image, x0, y0, x1, y1, diameter, (uint8_t)rgba, &p, (im_dither)method, amount);
    } else if (kind == IM_BRUSH_BLUR) {
      im_edit_blur_stroke(&image, x0, y0, x1, y1, diameter, (uint8_t)rgba, amount, (im_blur_method)method);
    } else if (kind == IM_BRUSH_VELOCITY && !tip)
      velocity_preview(&image, x0, y0, x1, y1, diameter, rgba);
    else
      im_edit_brush(&image, x0, y0, x1, y1, (im_brush_kind)kind, diameter, rgba, 0x81aa27);
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++) {
        size_t index = (size_t)j * w + i;
        const uint8_t *p = image.p + index * 4;
        uint32_t c = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
        if (p[3] < 255) {
          uint32_t checker = (i / cell + j / cell) % 2 ? view_theme_mix(bg, ink, 12) : bg;
          c = view_theme_mix(checker, c, p[3] * 100 / 255);
        }
        pixels[index] = c;
      }
    free(image.p);
  }
  for (int j = 0; j < h; j++)
    memcpy(out + (size_t)(y + j) * stride + x, cache->pixels + (size_t)j * w, (size_t)w * 4);
}
void view_brush_preview(uint32_t *pixels, int stride, int x, int y, int w, int h, int kind, int size, uint32_t rgba,
                        uint32_t background, double scale) {
  int difference = abs((int)(rgba >> 24) - (int)(background >> 16)) +
                   abs((int)(rgba >> 16 & 255) - (int)(background >> 8 & 255)) +
                   abs((int)(rgba >> 8 & 255) - (int)(background & 255));
  if ((rgba & 255) < 48 || difference < 60)
    rgba = view_theme_text_on(background, view_theme()->text) << 8 | 255;
  preview(pixels, stride, x, y, w, h, kind, (int)fmin(8, fmax(4, size)), rgba, background, scale, 0);
}
void view_brush_tip(uint32_t *pixels, int stride, int x, int y, int w, int h, int kind, int size, uint32_t rgba,
                    uint32_t background, double scale) {
  preview(pixels, stride, x, y, w, h, kind, size, rgba, background, scale, 1);
}
void view_brush_previews_close(void) {
  for (size_t i = 0; i < 2; i++)
    for (int k = 0; k < IM_BRUSH_COUNT; k++) {
      free(cached[i][k].pixels);
      cached[i][k] = (BrushPreview){0};
    }
}
