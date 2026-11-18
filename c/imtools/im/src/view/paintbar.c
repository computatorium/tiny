#include "paintbar.h"
#include "brush_preview.h"
#include "color_menu.h"
#include "edit.h"
#include "paint_font.h"
#include "theme.h"
#include "view.h"
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct box {
  int x, y, w, h;
};

enum { MAX_VISIBLE_SWATCHES = 96 };

struct paintbar {
  int shown, w, top, bottom, count, capacity;
  double scale;
  struct box brush, brush_name, brush_arrow;
  struct box size, slider, track, preview, color, color_pick, favorite;
  struct box palette_prev, palette_name, palette_next;
  struct box grip;
  struct box swatch_band, swatch_prev, swatch_next, add, swatches[MAX_VISIBLE_SWATCHES];
};

static struct paintbar bar;
static int detached, swatch_page, swatch_reveal = -1;
static struct {
  int from, to;
  double x, y;
} drag = {.from = -1, .to = -1};
static char current_palette_name[96];
static int current_brush_size;

static int scaled(double n, double scale) { return (int)lround(n * scale); }
static int pixels(double n) { return scaled(n, bar.scale); }

static struct box cell(int x, int y, int columns, int index, int unit, int gap, int row_step) {
  return (struct box){x + index % columns * (unit + gap), y + index / columns * row_step, unit, unit};
}

static int layout(struct paintbar *out, int w, int bottom, double scale, int count, int max_rows) {
  struct paintbar next = {.shown = 1, .w = w, .bottom = bottom, .scale = scale, .count = count};
  int unit = scaled(30, scale), gap = scaled(4, scale), row_step = unit + gap, pad = scaled(7, scale);
  int grip = scaled(20, scale), margin = grip + scaled(4, scale), right = w - scaled(10, scale);
  int width = right - margin, wide = width >= scaled(600, scale);
  int widths[] = {scaled(wide ? 118 : 96, scale), scaled(wide ? 115 : 82, scale), scaled(wide ? 146 : 133, scale)};
  struct box *groups[] = {&next.brush, &next.size, &next.color};
  int base = bottom - pad - unit, x = margin, y = base;
  for (size_t i = 0; i < sizeof widths / sizeof *widths; i++) {
    if (widths[i] > width)
      return 0;
    if (widths[i] > right - x) {
      x = margin;
      y -= row_step;
    }
    *groups[i] = (struct box){x, y, widths[i], unit};
    x += widths[i] + gap;
  }

  // Large palettes need both paging arrows and at least one color between them.
  int required_cells = count < 3 ? count + 3 : 6;
  int columns = (right - x + gap) / row_step;
  int full_columns = (width + gap) / row_step;
  int sparse = columns < 8 && count > columns - 3 && full_columns > columns;
  if (columns < required_cells || sparse) {
    x = margin;
    y -= row_step;
    columns = full_columns;
  }
  if (columns < 1)
    return 0;
  if (columns > MAX_VISIBLE_SWATCHES + 5)
    columns = MAX_VISIBLE_SWATCHES + 5;
  int band_rows = (required_cells - 1) / columns + 1;
  y -= (band_rows - 1) * row_step;
  if ((base - y) / row_step >= max_rows)
    return 0;
  int top = y - pad;
  if (!out)
    return bottom - top;

  int total = band_rows * columns;
  int label_cells = (scaled(64, scale) + gap + row_step - 1) / row_step;
  int label = columns >= 2 + label_cells && count <= total - 3 - label_cells;
  int index = 0;
  next.swatch_band = (struct box){x, y, right - x, band_rows * row_step - gap};
  next.palette_prev = cell(x, y, columns, index++, unit, gap, row_step);
  next.palette_next = cell(x, y, columns, index++, unit, gap, row_step);
  if (label) {
    next.palette_name = cell(x, y, columns, index, unit, gap, row_step);
    next.palette_name.w = label_cells * row_step - gap;
    index += label_cells;
  }
  int paged = count > total - index - 1 || count > MAX_VISIBLE_SWATCHES;
  int capacity = count;
  if (paged) {
    next.swatch_prev = cell(x, y, columns, index++, unit, gap, row_step);
    capacity = total - index - 2;
    if (capacity > MAX_VISIBLE_SWATCHES)
      capacity = MAX_VISIBLE_SWATCHES;
  }
  for (int i = 0; i < capacity; i++)
    next.swatches[i] = cell(x, y, columns, index++, unit, gap, row_step);
  next.add = cell(x, y, columns, index++, unit, gap, row_step);
  if (paged)
    next.swatch_next = cell(x, y, columns, index, unit, gap, row_step);

  int arrow = scaled(22, scale), brush_arrow = next.brush.x + next.brush.w - arrow;
  int brush_pad = scaled(4, scale);
  next.brush_name = (struct box){next.brush.x + brush_pad, next.brush.y, next.brush.w - arrow - brush_pad, unit};
  next.brush_arrow = (struct box){brush_arrow, next.brush.y, arrow, unit};
  int preview = scaled(38, scale), end = next.size.x + next.size.w - preview, track_pad = scaled(9, scale);
  int star_x = next.color.x + next.color.w - unit, track_h = scaled(3, scale);
  next.color_pick = (struct box){next.color.x, next.color.y, next.color.w - unit, unit};
  next.favorite = (struct box){star_x, next.color.y, unit, unit};
  next.preview = (struct box){end, next.size.y, preview, unit};
  next.slider = (struct box){next.size.x, next.size.y, next.size.w - preview, unit};
  next.track =
      (struct box){next.size.x + track_pad, next.size.y + (unit - track_h) / 2, next.slider.w - 2 * track_pad, track_h};
  next.top = top;
  next.grip = (struct box){0, top, grip, bottom - top};
  next.capacity = capacity;
  *out = next;
  return bottom - top;
}

static int fit_shelf(struct paintbar *out, int w, int bottom, double scale, int count) {
  if (w <= 0 || (out && bottom <= 0) || count < 0 || !isfinite(scale))
    return 0;
  // Device-sized clients can be physically small even when the desktop reports high DPI.
  double preferred = fmin(fmax(1, fmin(4, scale)), fmax(.65, w / 160.));
  for (int pass = 0; pass < 3; pass++) {
    int max_rows = pass == 0 ? 2 : 7;
    double minimum = fmax(.65, pass < 2 ? preferred * .8 : .65);
    double candidate = fmax(minimum, pass < 2 ? preferred : preferred * .75);
    for (;;) {
      int needed = layout(NULL, w, 0, candidate, count, max_rows);
      int reserve = detached ? 0 : scaled(28, candidate);
      if (!detached && pass == 2 && bottom < 126)
        reserve = 4;
      if (needed && (!out || needed <= bottom - reserve))
        return out ? layout(out, w, bottom, candidate, count, max_rows) : needed;
      if (candidate <= minimum)
        break;
      candidate = fmax(minimum, candidate * .9);
    }
  }
  return 0;
}

void paintbar_detached(int value) {
  value = !!value;
  if (detached != value) {
    detached = value;
    bar.shown = 0;
  }
}

int paintbar_measure(int w, double scale, int palette_count) { return fit_shelf(NULL, w, 0, scale, palette_count); }

int paintbar_layout(int w, int bottom, double scale, int palette_count) {
  bar.shown = 0;
  int needed = fit_shelf(&bar, w, bottom, scale, palette_count);
  if (needed && swatch_reveal >= 0 && swatch_reveal < bar.count && bar.capacity > 0) {
    swatch_page = swatch_reveal / bar.capacity;
    swatch_reveal = -1;
  }
  return needed;
}

static int last_page(void) { return bar.shown && bar.capacity > 0 ? (bar.count - 1) / bar.capacity : 0; }
static int current_page(void) {
  int last = last_page();
  return swatch_page < last ? swatch_page : last;
}

void paintbar_page(int step) {
  if (!step) {
    swatch_page = 0;
    swatch_reveal = -1;
  } else {
    swatch_page = (int)fmax(0, fmin(last_page(), current_page() + (double)step));
  }
}

void paintbar_reveal(int index) { swatch_reveal = index; }

static int contains(struct box r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

int paintbar_over(double x, double y) {
  return bar.shown && x >= 0 && x < bar.w && y >= (detached ? 0 : bar.top) && y < bar.bottom;
}

int paintbar_hit(double x, double y) {
  if (!paintbar_over(x, y))
    return PAINTBAR_NONE;
  const struct box *buttons[] = {&bar.brush,    &bar.slider, &bar.color_pick,  &bar.palette_prev, &bar.palette_next,
                                 &bar.favorite, &bar.grip,   &bar.swatch_prev, &bar.swatch_next,  &bar.add};
  const int targets[] = {PAINTBAR_BRUSH,        PAINTBAR_SIZE,     PAINTBAR_COLOR, PAINTBAR_PALETTE_PREV,
                         PAINTBAR_PALETTE_NEXT, PAINTBAR_FAVORITE, PAINTBAR_GRIP,  PAINTBAR_SWATCH_PREV,
                         PAINTBAR_SWATCH_NEXT,  PAINTBAR_ADD};
  for (size_t i = 0; i < sizeof targets / sizeof *targets; i++)
    if (contains(*buttons[i], x, y))
      return targets[i];
  int first = current_page() * bar.capacity;
  for (int i = 0; i < bar.capacity && i < bar.count - first; i++)
    if (contains(bar.swatches[i], x, y))
      return first + i;
  return PAINTBAR_NONE;
}

static int rect(struct box r, int *x, int *y, int *w, int *h) {
  if (!bar.shown)
    return 0;
  if (x)
    *x = r.x;
  if (y)
    *y = r.y;
  if (w)
    *w = r.w;
  if (h)
    *h = r.h;
  return 1;
}

int paintbar_add_rect(int *x, int *y, int *w, int *h) { return rect(bar.add, x, y, w, h); }
int paintbar_brush_rect(int *x, int *y, int *w, int *h) { return rect(bar.brush, x, y, w, h); }
int paintbar_grip_rect(int *x, int *y, int *w, int *h) { return rect(bar.grip, x, y, w, h); }

const char *paintbar_hint(double x, double y) {
  static char palette_hint[118], size_hint[64];
  switch (paintbar_hit(x, y)) {
  case PAINTBAR_GRIP:
    return detached ? "Dock Paint Controls" : "Float Paint Controls";
  case PAINTBAR_BRUSH:
    return "Choose a brush";
  case PAINTBAR_SIZE:
    snprintf(size_hint, sizeof size_hint, "%d px · drag or scroll to resize", current_brush_size);
    return size_hint;
  case PAINTBAR_COLOR:
    return "Choose a color";
  case PAINTBAR_FAVORITE:
    return "Toggle favorite color";
  case PAINTBAR_PALETTE_PREV:
  case PAINTBAR_PALETTE_NEXT:
    snprintf(palette_hint, sizeof palette_hint, "%s palette · %s",
             contains(bar.palette_prev, x, y) ? "Previous" : "Next", current_palette_name);
    return palette_hint;
  case PAINTBAR_SWATCH_PREV:
    return "Previous swatches";
  case PAINTBAR_SWATCH_NEXT:
    return "Next swatches";
  case PAINTBAR_ADD:
    return "Add a color from the picker or image";
  default:
    if (paintbar_hit(x, y) >= 0)
      return "Click to use, double-click to edit, or right-click for more";
    if (bar.shown && contains(bar.preview, x, y)) {
      snprintf(size_hint, sizeof size_hint, "%d px · scroll to resize", current_brush_size);
      return size_hint;
    }
    return bar.shown && contains(bar.palette_name, x, y) ? current_palette_name : NULL;
  }
}

int paintbar_wheel_hit(double x, double y) {
  if (!paintbar_over(x, y))
    return PAINTBAR_NONE;
  if (contains(bar.size, x, y))
    return PAINTBAR_SIZE;
  if (contains(bar.palette_prev, x, y) || contains(bar.palette_next, x, y) || contains(bar.palette_name, x, y))
    return PAINTBAR_PALETTE_NEXT;
  if (contains(bar.brush, x, y))
    return PAINTBAR_BRUSH;
  if (contains(bar.swatch_band, x, y))
    return bar.swatch_prev.w ? PAINTBAR_SWATCH_NEXT : PAINTBAR_PALETTE_NEXT;
  return paintbar_hit(x, y);
}

void paintbar_drag(int from, int to, double x, double y) {
  drag.from = (isfinite(x) && isfinite(y)) ? from : -1;
  drag.to = to;
  drag.x = x;
  drag.y = y;
}

int paintbar_drop_target(double x, double y) {
  if (!bar.shown || drag.from < 0 || drag.from >= bar.count)
    return -1;
  int hit = paintbar_hit(x, y);
  if (hit == PAINTBAR_ADD)
    return bar.count - 1;
  if (hit < 0)
    return -1;
  int first = current_page() * bar.capacity;
  struct box swatch = bar.swatches[hit - first];
  int insert = hit + (x >= swatch.x + swatch.w * .5);
  return insert - (insert > drag.from);
}

int paintbar_drag_edge(double x, double y) {
  if (!bar.shown || !bar.swatch_prev.w || !isfinite(x) || !isfinite(y) || y < bar.swatch_band.y ||
      y >= bar.swatch_band.y + bar.swatch_band.h)
    return 0;
  int page = current_page();
  if (page > 0 && (x < bar.grip.w || contains(bar.swatch_prev, x, y)))
    return -1;
  if (page < last_page() && (x >= bar.w - pixels(10) || contains(bar.swatch_next, x, y)))
    return 1;
  return 0;
}

static double size_fraction(int value, int min, int max) {
  if (value <= min || min >= max)
    return 0;
  if (value >= max)
    return 1;
  return log(((double)value + 1) / ((double)min + 1)) / log(((double)max + 1) / ((double)min + 1));
}

int paintbar_size_at(double x, int min, int max) {
  if (!bar.shown || !isfinite(x) || min >= max || x <= bar.track.x)
    return min;
  if (x >= bar.track.x + bar.track.w - 1)
    return max;
  double t = (x - bar.track.x) / (bar.track.w - 1);
  double base = (double)min + 1;
  return (int)lround(base * pow(((double)max + 1) / base, t) - 1);
}

static void fill(uint32_t *frame, struct box r, uint32_t color) {
  for (int y = r.y; y < r.y + r.h; y++) {
    uint32_t *line = frame + (size_t)y * bar.w + r.x;
    for (int x = 0; x < r.w; x++)
      line[x] = color;
  }
}

static struct box inset(struct box r, int n) { return (struct box){r.x + n, r.y + n, r.w - 2 * n, r.h - 2 * n}; }

static int corner_inset(int radius, int edge) {
  if (edge >= radius)
    return 0;
  double dy = radius - edge - .5;
  return (int)lround(radius - sqrt(radius * radius - dy * dy));
}

static void rounded_span(uint32_t *frame, struct box r, int radius, int left, int right, uint32_t color) {
  for (int y = 0; y < r.h; y++) {
    int edge = y < r.h / 2 ? y : r.h - y - 1, offset = corner_inset(radius, edge);
    int x0 = r.x + offset > left ? r.x + offset : left;
    int x1 = r.x + r.w - offset < right ? r.x + r.w - offset : right;
    if (x0 < x1)
      fill(frame, (struct box){x0, r.y + y, x1 - x0, 1}, color);
  }
}

static void round_box(uint32_t *frame, struct box r, int radius, uint32_t color) {
  rounded_span(frame, r, radius, r.x, r.x + r.w, color);
}

static void panel(uint32_t *frame, struct box r, uint32_t edge, uint32_t face) {
  int line = pixels(1), radius = pixels(5);
  round_box(frame, r, radius, edge);
  round_box(frame, inset(r, line), radius - line, face);
}

static void segment(uint32_t *frame, struct box panel, struct box part, uint32_t color) {
  int line = pixels(1);
  rounded_span(frame, inset(panel, line), pixels(5) - line, part.x, part.x + part.w, color);
}

static void text(struct paint_font *font, struct box r, const char *label, enum paint_font_size size, uint32_t color) {
  paint_font_draw(font, r.x, r.y, r.w, r.h, label, size, color);
}

static void arrow(uint32_t *frame, struct box r, int direction, uint32_t color) {
  double cx = r.x + r.w * .5, cy = r.y + r.h * .5, s = bar.scale;
  int extent = pixels(6);
  for (int y = (int)cy - extent; y <= (int)cy + extent; y++) {
    for (int x = (int)cx - extent; x <= (int)cx + extent; x++) {
      double px = x + .5 - cx, py = y + .5 - cy;
      double dx = direction ? direction * px : py, dy = fabs(direction ? py : px);
      double along = fmax(0, fmin(3.5 * s, (1.75 * s - dx + dy) * .5));
      double distance = hypot(dx - 1.75 * s + along, dy - along);
      int coverage = (int)lround(100 * fmax(0, fmin(1, .65 * s + .5 - distance)));
      if (coverage) {
        uint32_t *p = frame + (size_t)y * bar.w + x;
        *p = view_theme_mix(*p, color, coverage);
      }
    }
  }
}

static uint32_t composite(uint32_t rgba, unsigned bg) {
  unsigned a = rgba & 255, gray = bg * (255 - a);
  unsigned r = ((rgba >> 24) * a + gray + 127) / 255;
  unsigned g = (((rgba >> 16) & 255) * a + gray + 127) / 255;
  unsigned b = (((rgba >> 8) & 255) * a + gray + 127) / 255;
  return r << 16 | g << 8 | b;
}

static void color_chip(uint32_t *frame, struct box r, int radius, uint32_t rgba, uint32_t edge) {
  int line = pixels(1), tile = pixels(4);
  round_box(frame, r, radius, edge);
  r = inset(r, line);
  radius -= line;
  if ((rgba & 255) == 255) {
    round_box(frame, r, radius, rgba >> 8);
    return;
  }
  uint32_t check[] = {composite(rgba, 88), composite(rgba, 166)};
  for (int y = 0; y < r.h; y++) {
    int offset = corner_inset(radius, y < r.h / 2 ? y : r.h - y - 1);
    uint32_t *p = frame + (size_t)(r.y + y) * bar.w + r.x;
    for (int x = offset; x < r.w - offset; x++)
      p[x] = check[((x / tile) ^ (y / tile)) & 1];
  }
}

static void favorite_star(uint32_t *frame, struct box r, int saved, uint32_t ink) {
  static const unsigned rows[] = {0x040, 0x040, 0x0e0, 0x0e0, 0x1fff, 0xffe, 0x7fc,
                                  0x3f8, 0x3f8, 0x358, 0x71c, 0x60c,  0x404};
  enum { EDGE = sizeof rows / sizeof *rows };
  int edge = pixels(EDGE), x = r.x + (r.w - edge) / 2, y = r.y + (r.h - edge) / 2;
  for (int i = 0; i < EDGE; i++) {
    unsigned row = rows[i];
    unsigned interior = i > 0 && i < EDGE - 1 ? row & (row >> 1) & (row << 1) & rows[i - 1] & rows[i + 1] : 0;
    unsigned ink_row = saved ? row : row & ~interior;
    for (int j = 0; j < EDGE; j++)
      if (ink_row & (1u << j)) {
        struct box pixel = {x + pixels(j), y + pixels(i), pixels(j + 1) - pixels(j), pixels(i + 1) - pixels(i)};
        fill(frame, pixel, ink);
      }
  }
}

struct paintbar_key {
  ViewTheme theme;
  double scale;
  unsigned theme_revision;
  int w, h, count, slots, visible, first, detached, hover, pressed, favorite, size, min, max;
  int drag_from, drag_to, drag_x, drag_y;
  int kind, preview_method, preview_amount;
  uint32_t rgba, drag_color, colors[MAX_VISIBLE_SWATCHES];
  char brush[96], palette[96];
};

static struct {
  struct paintbar_key key;
  uint32_t *pixels;
  size_t capacity;
  uint64_t stamp;
  int valid;
} cache;

void paintbar_close(void) {
  free(cache.pixels);
  cache.pixels = NULL;
  cache.capacity = 0;
  cache.valid = 0;
}

static uint32_t face(const struct paintbar_key *key, int target, uint32_t idle) {
  if (key->hover != target)
    return idle;
  return key->pressed == target ? view_theme_mix(key->theme.hover, key->theme.text, 17) : key->theme.hover;
}

static void arrow_button(uint32_t *frame, const struct paintbar_key *key, struct box r, int target, int direction,
                         int enabled, uint32_t border) {
  const ViewTheme *theme = &key->theme;
  uint32_t background = enabled ? face(key, target, theme->control) : theme->control;
  uint32_t ink =
      enabled ? view_theme_text_on(background, theme->text) : view_theme_mix(theme->muted, theme->control, 65);
  panel(frame, r, border, background);
  arrow(frame, r, direction, ink);
}

static void grip_checker(uint32_t *frame, struct box r, int dark) {
  int tile = pixels(3), rows = 10;
  int x = r.x + (r.w - 3 * tile) / 2, y = r.y + (r.h - rows * tile) / 2;
  uint32_t first = dark ? 0x535353 : 0xb7b7b7, second = dark ? 0x777777 : 0xd3d3d3;
  for (int j = 0; j < rows; j++)
    for (int i = 0; i < 3; i++)
      fill(frame, (struct box){x + i * tile, y + j * tile, tile, tile}, (i + j) & 1 ? first : second);
}

static void add_swatch(uint32_t *frame, const struct paintbar_key *key) {
  const ViewTheme *theme = &key->theme;
  struct box r = bar.add;
  uint32_t background = face(key, PAINTBAR_ADD, theme->control);
  uint32_t ink = view_theme_text_on(background, theme->text);
  panel(frame, r, ink, background);
  int n = pixels(7), line = pixels(1);
  int x = r.x + (r.w - n) / 2, y = r.y + (r.h - n) / 2;
  fill(frame, (struct box){x, y + (n - line) / 2, n, line}, ink);
  fill(frame, (struct box){x + (n - line) / 2, y, line, n}, ink);
}

static void drag_swatch(uint32_t *frame, const struct paintbar_key *key) {
  if (key->drag_from < 0)
    return;
  struct box marker = {0};
  if (key->drag_to >= 0 && key->drag_to != key->drag_from) {
    int before = key->drag_to + (key->drag_to > key->drag_from);
    if (before >= key->count)
      marker = bar.add;
    else if (before >= key->first && before - key->first < key->visible)
      marker = bar.swatches[before - key->first];
    else if (key->visible && before - key->first == key->visible) {
      marker = bar.swatches[key->visible - 1];
      marker.x += marker.w;
    }
  }
  int w = bar.add.w, x = key->drag_x - w / 2, y = bar.top + key->drag_y - w - pixels(3);
  x = (int)fmax(0, fmin(bar.w - w, x));
  y = (int)fmax(bar.top, fmin(bar.bottom - w, y));
  struct box lift = {x, y, w, w};
  color_chip(frame, lift, pixels(5), key->drag_color, key->theme.accent);
  if (marker.w) {
    int line = pixels(2);
    fill(frame, (struct box){marker.x - line / 2, marker.y, line, marker.h}, key->theme.accent);
  }
}

static void brush_tip(uint32_t *frame, const struct paintbar_key *key) {
  struct box tip = inset(bar.preview, pixels(3));
  uint32_t control = key->theme.control, rgb = key->rgba >> 8;
  int distance = 0;
  for (int shift = 0; shift < 24; shift += 8) {
    int delta = (int)(rgb >> shift & 255) - (int)(control >> shift & 255);
    distance += delta * delta;
  }
  uint32_t background =
      (key->rgba & 255) && distance < 40 * 40 ? view_theme_mix(control, view_theme_ink(rgb), 17) : control;
  view_brush_tip(frame, bar.w, tip.x, tip.y, tip.w, tip.h, key->kind, key->size, key->rgba, background, bar.scale);
  int radius = pixels(7);
  for (int y = 0; y < radius; y++) {
    int width = corner_inset(radius, y), lower = tip.y + tip.h - y - 1, right = tip.x + tip.w - width;
    fill(frame, (struct box){tip.x, tip.y + y, width, 1}, control);
    fill(frame, (struct box){right, tip.y + y, width, 1}, control);
    fill(frame, (struct box){tip.x, lower, width, 1}, control);
    fill(frame, (struct box){right, lower, width, 1}, control);
  }
}

static void render(uint32_t *frame, const struct paintbar_key *key) {
  const ViewTheme *theme = &key->theme;
  int hover = key->hover, pressed = key->pressed, line = pixels(1);
  uint32_t border = theme->high_contrast ? theme->border : view_theme_mix(theme->panel, theme->border, 68);
  fill(frame, (struct box){0, bar.top, key->w, key->h}, theme->panel);
  if (!key->detached)
    fill(frame, (struct box){0, bar.top, key->w, line}, border);
  struct paint_font font;
  paint_font_open(&font, frame, key->w, bar.top, key->h, key->scale);

  uint32_t brush_face = face(key, PAINTBAR_BRUSH, theme->control);
  panel(frame, bar.brush, border, brush_face);
  uint32_t brush_ink = view_theme_text_on(brush_face, theme->text);
  text(&font, bar.brush_name, key->brush, PAINT_FONT_VALUE, brush_ink);
  arrow(frame, bar.brush_arrow, 0, brush_ink);

  panel(frame, bar.size, border, theme->control);
  struct box range = bar.track;
  int knob_x = range.x + (int)lround((range.w - 1) * size_fraction(key->size, key->min, key->max));
  round_box(frame, range, range.h / 2, view_theme_mix(theme->control, theme->muted, 45));
  rounded_span(frame, range, range.h / 2, range.x, knob_x + 1, theme->accent);
  int knob = pixels(12);
  struct box thumb = {knob_x - knob / 2, bar.slider.y + (bar.slider.h - knob) / 2, knob, knob};
  uint32_t knob_color = hover == PAINTBAR_SIZE || pressed == PAINTBAR_SIZE ? theme->accent : theme->control;
  round_box(frame, thumb, knob / 2, theme->accent);
  round_box(frame, inset(thumb, line), knob / 2 - line, knob_color);
  brush_tip(frame, key);

  panel(frame, bar.color, border, theme->control);
  segment(frame, bar.color, bar.color_pick, face(key, PAINTBAR_COLOR, theme->control));
  segment(frame, bar.color, bar.favorite, face(key, PAINTBAR_FAVORITE, theme->control));
  int chip = pixels(15), chip_x = bar.color.x + pixels(6), chip_y = bar.color.y + (bar.color.h - chip) / 2;
  color_chip(frame, (struct box){chip_x, chip_y, chip, chip}, pixels(3), key->rgba, border);
  char hex[10];
  if ((key->rgba & 255) == 255)
    snprintf(hex, sizeof hex, "#%06X", (unsigned)(key->rgba >> 8));
  else
    snprintf(hex, sizeof hex, "#%08X", (unsigned)key->rgba);
  int label_x = chip_x + chip + pixels(4);
  struct box hex_label = {label_x, bar.color.y, bar.favorite.x - label_x - pixels(4), bar.color.h};
  text(&font, hex_label, hex, bar.color.w < pixels(140) ? PAINT_FONT_CAPTION : PAINT_FONT_HEX, theme->text);
  fill(frame, (struct box){bar.favorite.x, bar.favorite.y + pixels(8), line, bar.favorite.h - pixels(16)}, border);
  uint32_t star = key->favorite ? view_theme_mix(theme->yellow, theme->text, theme->dark ? 16 : 34) : theme->muted;
  favorite_star(frame, bar.favorite, key->favorite, star);

  arrow_button(frame, key, bar.palette_prev, PAINTBAR_PALETTE_PREV, -1, 1, border);
  arrow_button(frame, key, bar.palette_next, PAINTBAR_PALETTE_NEXT, 1, 1, border);
  text(&font, bar.palette_name, key->palette, PAINT_FONT_BUTTON, theme->text);
  for (int i = 0; i < key->visible; i++) {
    int index = key->first + i;
    uint32_t color = key->colors[i], edge = color == key->rgba ? theme->accent : border;
    struct box r = bar.swatches[i];
    if (key->drag_from == index) {
      panel(frame, r, border, theme->panel);
      continue;
    }
    if (hover == index)
      edge = pressed == index ? theme->accent : theme->text;
    color_chip(frame, r, pixels(5), color, edge);
  }
  if (bar.swatch_prev.w) {
    int prev = key->first > 0, next = key->count - key->first > key->slots;
    arrow_button(frame, key, bar.swatch_prev, PAINTBAR_SWATCH_PREV, -1, prev, border);
    arrow_button(frame, key, bar.swatch_next, PAINTBAR_SWATCH_NEXT, 1, next, border);
  }

  add_swatch(frame, key);
  if (hover == PAINTBAR_GRIP || pressed == PAINTBAR_GRIP)
    grip_checker(frame, bar.grip, theme->dark);
  drag_swatch(frame, key);
  paint_font_close(&font);
}

uint64_t paintbar_draw(uint32_t *frame, int w, int h, const char *brush, int size, int min, int max, uint32_t rgba,
                       const ViewPalette *palette, double pointer_x, double pointer_y, int pressed, int active,
                       int favorite) {
  (void)active;
  if (!bar.shown || !palette || palette->count < 0 || (palette->count && !palette->colors) || w != bar.w ||
      bar.bottom > h)
    return 0;
  struct paintbar_key key;
  memset(&key, 0, sizeof key);
  memcpy(&key.theme, view_theme(), sizeof key.theme);
  key.theme_revision = view_theme_revision();
  key.scale = bar.scale;
  key.w = w;
  key.h = bar.bottom - bar.top;
  key.count = bar.count < palette->count ? bar.count : palette->count;
  key.slots = bar.capacity;
  key.first = current_page() * bar.capacity;
  key.visible = (int)fmax(0, fmin(key.count - key.first, key.slots));
  key.detached = detached;
  key.hover = paintbar_hit(pointer_x, pointer_y);
  key.pressed = pressed;
  key.favorite = favorite;
  key.size = size;
  key.min = min;
  key.max = max;
  key.rgba = rgba;
  key.kind = im_brush_parse(brush);
  if (key.kind < 0)
    key.kind = IM_BRUSH_ROUND;
  if (key.kind == IM_BRUSH_BLUR) {
    key.preview_method = view_blur_method();
    key.preview_amount = view_blur_radius();
  } else if (key.kind == IM_BRUSH_DITHER) {
    key.preview_method = color_menu_method();
    key.preview_amount = color_menu_strength();
  }
  if (key.visible)
    memcpy(key.colors, palette->colors + key.first, (size_t)key.visible * sizeof *key.colors);
  key.drag_from = drag.from < key.count ? drag.from : -1;
  if (key.drag_from >= 0) {
    key.drag_to = drag.to < key.count ? drag.to : -1;
    key.drag_x = (int)lround(fmax(0, fmin(w - 1, drag.x)));
    key.drag_y = (int)lround(fmax(0, fmin(key.h - 1, drag.y - bar.top)));
    key.drag_color = palette->colors[key.drag_from];
  }
  snprintf(key.brush, sizeof key.brush, "%s", brush ? brush : "");
  snprintf(key.palette, sizeof key.palette, "%s", palette->name ? palette->name : "");
  memcpy(current_palette_name, key.palette, sizeof current_palette_name);
  current_brush_size = size;
  int cached = cache.valid && !memcmp(&key, &cache.key, sizeof key);
  if (!frame)
    return cache.stamp + !cached;
  size_t bytes = (size_t)w * key.h * sizeof *frame;
  uint32_t *strip = frame + (size_t)bar.top * w;
  if (cached) {
    memcpy(strip, cache.pixels, bytes);
    return cache.stamp;
  }
  cache.valid = 0;
  cache.stamp++;
  render(frame, &key);
  if (bytes > 8 * 1024 * 1024)
    return cache.stamp;
  if (bytes > cache.capacity) {
    void *pixels = realloc(cache.pixels, bytes);
    if (!pixels)
      return cache.stamp;
    cache.pixels = pixels;
    cache.capacity = bytes;
  }
  memcpy(cache.pixels, strip, bytes);
  memcpy(&cache.key, &key, sizeof key);
  cache.valid = 1;
  return cache.stamp;
}
