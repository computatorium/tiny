#ifndef IM_VIEW_PAINTBAR_H
#define IM_VIEW_PAINTBAR_H
#include "paint_palette.h"

enum {
  PAINTBAR_NONE = -1,
  PAINTBAR_BRUSH = -2,
  PAINTBAR_BRUSH_PREV = -3,
  PAINTBAR_BRUSH_NEXT = -4,
  PAINTBAR_SIZE = -5,
  PAINTBAR_COLOR = -6,
  PAINTBAR_PALETTE_PREV = -7,
  PAINTBAR_PALETTE_NEXT = -8,
  PAINTBAR_FAVORITE = -9,
  PAINTBAR_DOCK = -10,
  PAINTBAR_GRIP = -11,
  PAINTBAR_SWATCH_PREV = -12,
  PAINTBAR_SWATCH_NEXT = -13,
  PAINTBAR_ADD = -14,
};

void paintbar_detached(int value);
void paintbar_close(void);
int paintbar_measure(int w, double scale, int palette_count);
int paintbar_layout(int w, int bottom, double scale, int palette_count); // A negative palette count hides the toolbar.
int paintbar_over(double x, double y);
int paintbar_hit(double x, double y); // Nonnegative targets are swatch indices.
int paintbar_wheel_hit(double x, double y);
const char *paintbar_hint(double x, double y);
int paintbar_add_rect(int *x, int *y, int *w, int *h);
int paintbar_brush_rect(int *x, int *y, int *w, int *h);
int paintbar_grip_rect(int *x, int *y, int *w, int *h);
void paintbar_page(int step); // A zero step returns to the first page.
void paintbar_reveal(int index);
void paintbar_drag(int from, int to, double x, double y);
int paintbar_drop_target(double x, double y);
int paintbar_drag_edge(double x, double y);
int paintbar_size_at(double x, int min, int max);
// With a null frame, report the next draw's cache stamp without drawing.
uint64_t paintbar_draw(uint32_t *frame, int w, int h, const char *brush, int size, int min, int max, uint32_t rgba,
                       const ViewPalette *palette, double pointer_x, double pointer_y, int pressed, int active,
                       int favorite);
#endif
