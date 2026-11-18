#ifndef IM_VIEW_PAINT_FONT_H
#define IM_VIEW_PAINT_FONT_H
#include <stdint.h>

enum paint_font_size { PAINT_FONT_CAPTION, PAINT_FONT_VALUE, PAINT_FONT_HEX, PAINT_FONT_BUTTON, PAINT_FONT_COUNT };

struct paint_font {
  uint32_t *pixels;
  int w, top, h;
  double scale;
  void *native;
  int left_aligned;
};

void paint_font_open(struct paint_font *font, uint32_t *pixels, int w, int top, int h, double scale);
int paint_font_width(const struct paint_font *font, const char *label, enum paint_font_size size);
void paint_font_draw(struct paint_font *font, int x, int y, int w, int h, const char *label, enum paint_font_size size,
                     uint32_t rgb);
void paint_font_close(struct paint_font *font);
#endif
