#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "picker.h"
#include "../common/config.h"
#include "../common/glyph.h"
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

typedef struct {
  Box hl, loupe, hint, screen;
  double scale;
  int cx, cy, zoom, unit, pulse;
  bool swatch;
  char label[64];
  const char *hint_text;
} Layout;

Picker picker;
static struct {
  const Win *wins;
  Box screens[16], clip;
  uint32_t *bright;
  uint64_t pulse_start, pulse_next;
  int pulse;
  bool guides, loupe, hints, motion;
  PickMode mode;
  PickerStyle style;
  uint32_t ink[256];
  PickerFont font;
  PickerFontLoader load_font;
  double ui_scale, screen_scale[16];
  int nwins, nscreens, hover, cx, cy, ax, ay;
  bool can_snap, snap, down, mouse_drag, keyboard, drawn, cuts_windows;
  Layout shown;
} overlay;

Box picker_box(Box logical) {
  double x = ((double)logical.x - picker.view.x) * picker.scale, y = ((double)logical.y - picker.view.y) * picker.scale;
  int x0 = lround(x), y0 = lround(y);
  return (Box){x0, y0, lround(x + logical.w * picker.scale) - x0, lround(y + logical.h * picker.scale) - y0};
}

Box picker_desktop_box(Box pixels) {
  int x = floor(pixels.x / picker.scale), y = floor(pixels.y / picker.scale);
  return (Box){picker.view.x + x, picker.view.y + y, (int)ceil((pixels.x + pixels.w) / picker.scale) - x,
               (int)ceil((pixels.y + pixels.h) / picker.scale) - y};
}

static bool inside(Box b, int x, int y) { return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h; }
static Box grow(Box b, int t) { return (Box){b.x - t, b.y - t, b.w + 2 * t, b.h + 2 * t}; }

bool picker_font_alloc(PickerFont *font, int cell, int height) {
  if (cell < 1 || height < 1 || cell > 256 || height > 256)
    return false;
  font->pixels = calloc((size_t)cell * PICKER_GLYPHS * height, sizeof *font->pixels);
  font->cell = cell, font->height = height;
  return font->pixels != NULL;
}

static void refresh_font(void) {
  free(overlay.font.pixels);
  overlay.font = (PickerFont){0};
  if (overlay.load_font && !overlay.load_font(&overlay.font, overlay.ui_scale)) {
    free(overlay.font.pixels);
    overlay.font = (PickerFont){0};
  }
  overlay.drawn = false;
  picker.dirty = true;
}

void picker_set_style(PickerStyle style, PickerFontLoader loader) {
  overlay.style = style;
  uint32_t bg = style.panel, ink = style.text;
  for (unsigned a = 0; a < 256; a++) {
    uint32_t rb = (((ink & 0xff00ff) * a + (bg & 0xff00ff) * (256 - a)) >> 8) & 0xff00ff;
    uint32_t g = (((ink & 0xff00) * a + (bg & 0xff00) * (256 - a)) >> 8) & 0xff00;
    overlay.ink[a] = rb | g;
  }
  overlay.ink[255] = ink;
  overlay.load_font = loader;
  refresh_font();
}

static void scale_at(int x, int y) {
  double scale = picker.scale;
  for (int i = 0; i < overlay.nscreens; i++)
    if (inside(overlay.screens[i], x, y) && overlay.screen_scale[i] > 0)
      scale = overlay.screen_scale[i];
  scale = fmin(8, fmax(0.5, scale));
  if (overlay.ui_scale != scale) {
    overlay.ui_scale = scale;
    picker.unit = hi(1, lround(scale));
    refresh_font();
  }
}

void picker_set_screen_scale(Box desktop, double scale) {
  for (int i = 0; i < overlay.nscreens; i++)
    if (same(picker_box(desktop), overlay.screens[i]))
      overlay.screen_scale[i] = scale;
  scale_at(overlay.cx, overlay.cy);
}

static Box drag_box(void) {
  return (Box){lo(overlay.ax, overlay.cx), lo(overlay.ay, overlay.cy), abs(overlay.cx - overlay.ax) + 1,
               abs(overlay.cy - overlay.ay) + 1};
}

static bool selecting_region(void) { return overlay.keyboard || overlay.mouse_drag; }

enum { PULSE_MS = 100, PULSE_STEP_MS = 16 };

static uint64_t picker_now(void) {
#ifdef _WIN32
  return GetTickCount64();
#else
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now))
    return 0;
  return (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
#endif
}

void picker_set_motion(bool allowed) {
  overlay.motion &= allowed;
  if (!overlay.motion && overlay.pulse_next) {
    overlay.pulse_next = 0, overlay.pulse = 0;
    picker.dirty = true;
  }
}

static void pulse(void) {
  if (overlay.motion && overlay.drawn) {
    overlay.pulse_start = picker_now();
    if (!overlay.pulse_start)
      return;
    overlay.pulse_next = overlay.pulse_start + PULSE_STEP_MS;
    overlay.pulse = 255;
  }
}

int picker_motion_ms(void) {
  if (!overlay.pulse_next || picker.done)
    return -1;
  uint64_t now = picker_now();
  return now < overlay.pulse_next ? (int)(overlay.pulse_next - now) : 0;
}

void picker_tick(void) {
  if (picker_motion_ms() != 0)
    return;
  uint64_t now = picker_now(), elapsed = now - overlay.pulse_start;
  overlay.pulse = elapsed >= PULSE_MS ? 0 : 255 * (PULSE_MS - elapsed) / PULSE_MS;
  overlay.pulse_next = overlay.pulse ? now + PULSE_STEP_MS : 0;
  picker.dirty = true;
}

static void rehover(void) {
  int previous = overlay.hover;
  overlay.hover = -1;
  for (int i = 0; overlay.snap && !selecting_region() && i < overlay.nwins && overlay.hover < 0; i++)
    if (overlay.wins[i].r.w && inside(picker_box(overlay.wins[i].r), overlay.cx, overlay.cy))
      overlay.hover = i;
  if (overlay.hover >= 0 && overlay.hover != previous)
    pulse();
  else if (overlay.hover < 0 && !selecting_region())
    overlay.pulse_next = 0, overlay.pulse = 0;
  picker.dirty = true;
}

void picker_move(double x, double y) {
  if (picker.done)
    return;
  int cx = x < 0               ? 0
           : x >= picker.width ? picker.width - 1
                               : (int)x,
      cy = y < 0                ? 0
           : y >= picker.height ? picker.height - 1
                                : (int)y;
  if (cx == overlay.cx && cy == overlay.cy && overlay.drawn)
    return;
  overlay.cx = cx, overlay.cy = cy;
  scale_at(cx, cy);
  if (overlay.down && overlay.mode != PICK_SAMPLE && !overlay.mouse_drag &&
      (abs(cx - overlay.ax) > 3 * picker.unit || abs(cy - overlay.ay) > 3 * picker.unit)) {
    overlay.mouse_drag = true;
    pulse();
  }
  rehover();
}

void picker_finish(int result) { picker.result = result, picker.done = true; }

void picker_press(void) {
  if (!picker.done && !overlay.down && !overlay.keyboard)
    overlay.down = true, overlay.ax = overlay.cx, overlay.ay = overlay.cy;
}

static void confirm_selection(void) {
  if (overlay.mode == PICK_SAMPLE)
    picker_finish(PICK_COLOR);
  else if (selecting_region())
    picker.region = drag_box(), picker_finish(PICK_REGION);
  else if (overlay.hover >= 0)
    picker.window = overlay.hover, picker_finish(PICK_WINDOW);
}

void picker_release(void) {
  if (picker.done || !overlay.down)
    return;
  confirm_selection();
  overlay.down = overlay.mouse_drag = false;
}

void picker_key(int k) {
  if (picker.done)
    return;
  if (k == K_ESC)
    picker_finish(PICK_CANCEL);
  else if (k == K_ENTER) {
    if (overlay.mode == PICK_SAMPLE || selecting_region() || overlay.hover >= 0)
      confirm_selection();
    else if (!overlay.down) {
      overlay.keyboard = true, overlay.ax = overlay.cx, overlay.ay = overlay.cy;
      pulse();
      rehover();
    }
  } else if (k == K_SPACE && overlay.can_snap)
    overlay.snap = !overlay.snap, rehover();
  else if (k >= K_LEFT && k <= K_DOWN)
    picker_move(overlay.cx + (k == K_RIGHT) - (k == K_LEFT), overlay.cy + (k == K_DOWN) - (k == K_UP));
}

static void fill(Box b, uint32_t c) {
  b = meet(b, overlay.clip);
  if (empty(b))
    return;
  for (int y = b.y; y < b.y + b.h; y++)
    for (uint32_t *p = picker.pixels + (size_t)y * picker.width + b.x, *e = p + b.w; p < e; p++)
      *p = c;
}

static void ring(Box b, int t, uint32_t c) {
  fill((Box){b.x - t, b.y - t, b.w + 2 * t, t}, c), fill((Box){b.x - t, b.y + b.h, b.w + 2 * t, t}, c);
  fill((Box){b.x - t, b.y, t, b.h}, c), fill((Box){b.x + b.w, b.y, t, b.h}, c);
}

static int glyph_advance(char ch, const uint8_t **rows, int *left) {
  *rows = imtools_glyph(tolower((unsigned char)ch));
  if (!*rows)
    return 3;
  unsigned mask = 0;
  for (int y = 0; y < 7; y++)
    mask |= (*rows)[y];
  int right = 4;
  while (!(mask & (16 >> *left)))
    ++*left;
  while (!(mask & (16 >> right)))
    --right;
  return right - *left + 2;
}

static unsigned glyph_index(char c) { return c >= ' ' && c <= '~' ? (unsigned)(c - ' ') : '?' - ' '; }

static int text_width(const char *s, int px) {
  int width = 0;
  if (overlay.font.pixels) {
    for (; *s; s++)
      width += overlay.font.advance[glyph_index(*s)];
    return width;
  }
  for (; *s; s++) {
    const uint8_t *rows = NULL;
    int left = 0;
    width += glyph_advance(*s, &rows, &left);
  }
  return width ? (width - 1) * px : 0;
}

static void native_text(int x, int y, const char *s) {
  const PickerFont *font = &overlay.font;
  for (; *s; s++) {
    unsigned i = glyph_index(*s);
    int width = font->advance[i];
    Box b = meet(overlay.clip, (Box){x, y, lo(width, font->cell), font->height});
    if (!empty(b)) {
      for (int row = b.y; row < b.y + b.h; row++) {
        const uint32_t *src = font->pixels + (size_t)(row - y) * font->cell * PICKER_GLYPHS + i * font->cell + b.x - x;
        uint32_t *dst = picker.pixels + (size_t)row * picker.width + b.x;
        for (int col = 0; col < b.w; col++)
          dst[col] = overlay.ink[(src[col] >> 8) & 255];
      }
    }
    x += width;
  }
}

static void text(int x, int y, const char *s, int px, uint32_t c) {
  if (overlay.font.pixels) {
    native_text(x, y, s);
    return;
  }
  for (; *s; s++) {
    const uint8_t *rows = NULL;
    int left = 0, advance = glyph_advance(*s, &rows, &left);
    for (int r = 0; rows && r < 7; r++)
      for (int b = 0; b < advance - 1; b++)
        if (rows[r] & (16 >> (b + left)))
          fill((Box){x + b * px, y + r * px, px, px}, c);
    x += advance * px;
  }
}

static uint32_t pixel(int x, int y) { return overlay.bright[(size_t)y * picker.width + x]; }

enum { SHADOW = 0x000000, SAMPLES = 15 };

static int text_px(void) { return hi(1, lround(2 * overlay.ui_scale)); }
static int line_height(int px) { return overlay.font.pixels ? overlay.font.height : 7 * px; }

static void pill(Box b) { fill(b, overlay.style.panel), ring(b, picker.unit, overlay.style.border); }

static const char *hint_text(int width, int px) {
  const char *full, *compact, *short_hint;
  bool record = overlay.mode == PICK_RECORDING;
  if (overlay.mode == PICK_SAMPLE) {
    full = "Click or Enter to pick   Arrows move one pixel   Esc cancels";
    compact = "Click or Enter to pick   Esc cancels";
    short_hint = "Enter / Esc";
  } else if (overlay.keyboard) {
    compact = record ? "Enter to record   Esc cancels" : "Enter to capture   Esc cancels";
    full = record ? "Arrows resize   Enter to record   Esc cancels" : "Arrows resize   Enter to capture   Esc cancels";
    short_hint = "Enter / Esc";
  } else if (overlay.mouse_drag) {
    full = record ? "Release to record   Esc cancels" : "Release to capture   Esc cancels";
    compact = record ? "Release to record" : "Release to capture";
    short_hint = "Release / Esc";
  } else if (overlay.snap) {
    full = overlay.hover >= 0
               ? "Click or Enter picks window   Drag selects region   Space disables snapping   Esc cancels"
               : "Drag or Enter selects region   Space disables snapping   Esc cancels";
    compact =
        overlay.hover >= 0 ? "Click window or drag   Space toggles snapping" : "Drag or Enter   Space toggles snapping";
    short_hint = overlay.hover >= 0 ? "Click / Drag / Esc" : "Drag / Enter / Esc";
  } else {
    full = overlay.can_snap ? "Drag or Enter to select   Space enables snapping   Esc cancels"
                            : "Drag or Enter to select   Arrows move   Esc cancels";
    compact = overlay.can_snap ? "Drag or Enter   Space toggles snapping" : "Drag or Enter   Esc cancels";
    short_hint = "Drag / Enter / Esc";
  }
  if (text_width(full, px) <= width)
    return full;
  if (text_width(compact, px) <= width)
    return compact;
  if (text_width(short_hint, px) <= width)
    return short_hint;
  return text_width("Esc", px) <= width ? "Esc" : NULL;
}

static void label_text(char *out, size_t n, Box highlight, bool compact) {
  if (overlay.mode == PICK_SAMPLE) {
    uint32_t c = pixel(overlay.cx, overlay.cy);
    if (compact)
      snprintf(out, n, "#%06x", c);
    else
      snprintf(out, n, "#%06x  rgb(%u, %u, %u)", c, c >> 16, c >> 8 & 255, c & 255);
    return;
  }
  Box b = picker_desktop_box((Box){overlay.cx, overlay.cy, 1, 1});
  if (selecting_region()) {
    b = picker_desktop_box(highlight);
    if (overlay.mode == PICK_SCREENSHOT)
      b.w = highlight.w, b.h = highlight.h;
  } else if (overlay.hover >= 0) {
    const Win *window = &overlay.wins[overlay.hover];
    b = window->r;
    if (overlay.mode == PICK_SCREENSHOT && overlay.cuts_windows) {
      b = picker_desktop_box(highlight);
      b.w = highlight.w, b.h = highlight.h;
    } else if (overlay.mode == PICK_SCREENSHOT)
      b.w = window->pixel_w, b.h = window->pixel_h;
  } else
    b.w = b.h = 0;

  if (empty(b))
    snprintf(out, n, "%d, %d", b.x, b.y);
  else if (compact)
    snprintf(out, n, "%dx%d", b.w, b.h);
  else if (overlay.mode == PICK_SCREENSHOT)
    snprintf(out, n, "%dx%d px  (%d, %d)", b.w, b.h, b.x, b.y);
  else
    snprintf(out, n, "%dx%d%+d%+d", b.w, b.h, b.x, b.y);
}

static int area(Box b) { return empty(b) ? 0 : b.w * b.h; }

static Layout layout(void) {
  int u = picker.unit, px = text_px(), gap = 20 * u, pad = 6 * u, line = line_height(px);
  Box frame = {0, 0, picker.width, picker.height};
  Layout L = {.cx = overlay.cx,
              .cy = overlay.cy,
              .screen = frame,
              .unit = u,
              .pulse = overlay.pulse,
              .scale = overlay.ui_scale};
  for (int i = 0; i < overlay.nscreens; i++)
    if (inside(overlay.screens[i], overlay.cx, overlay.cy))
      L.screen = meet(overlay.screens[i], frame);
  L.hl = selecting_region()   ? drag_box()
         : overlay.hover >= 0 ? meet(picker_box(overlay.wins[overlay.hover].r), frame)
                              : (Box){0};

  Box safe = grow(L.screen, -2 * u);
  if (empty(safe))
    return L;
  int label_height = line + 2 * pad;
  label_text(L.label, sizeof L.label, L.hl, false);
  int width = text_width(L.label, px) + 2 * pad;
  if (width > safe.w) {
    label_text(L.label, sizeof L.label, L.hl, true);
    width = text_width(L.label, px) + 2 * pad;
  }
  if (width > safe.w || label_height > safe.h)
    L.label[0] = 0, width = label_height = 0;
  if (overlay.mode == PICK_SAMPLE && width && width + line + pad <= safe.w)
    L.swatch = true, width += line + pad;

  if (overlay.loupe)
    L.zoom = hi(0, lo(8 * u, (lo(safe.w, safe.h - label_height) - 2 * pad) / SAMPLES));
  int image_size = L.zoom ? SAMPLES * L.zoom + 2 * pad : 0;
  int w = hi(image_size, width), h = image_size + label_height;
  bool left = selecting_region() && overlay.cx < overlay.ax, up = selecting_region() && overlay.cy < overlay.ay;
  int best = INT_MAX;
  for (int i = 0; w && i < 4; i++) {
    bool l = left ^ (i & 1), t = up ^ ((i >> 1) & 1);
    Box b = {l ? overlay.cx - gap - w : overlay.cx + gap, t ? overlay.cy - gap - h : overlay.cy + gap, w, h};
    b.x = hi(safe.x, lo(b.x, safe.x + safe.w - w));
    b.y = hi(safe.y, lo(b.y, safe.y + safe.h - h));
    int score =
        area(meet(b, L.hl)) + 2 * area(meet(b, (Box){overlay.cx - gap, overlay.cy - gap, 2 * gap + 1, 2 * gap + 1}));
    if (score < best)
      L.loupe = b, best = score;
  }

  L.hint_text = overlay.hints ? hint_text(safe.w - 2 * pad, px) : NULL;
  if (!L.hint_text)
    return L;
  int hw = text_width(L.hint_text, px) + 2 * pad, hh = line + 2 * pad;
  if (hh > safe.h)
    return L;
  int margin = lo(20 * u, (safe.h - hh) / 2);
  int x = safe.x + (safe.w - hw) / 2;
  Box obstacles = grow(L.loupe, 3 * u);
  best = INT_MAX;
  for (int i = 0; i < 2; i++) {
    Box b = {x, i ? safe.y + margin : safe.y + safe.h - hh - margin, hw, hh};
    Box touch = grow(b, gap);
    if ((!empty(L.loupe) && !empty(meet(b, obstacles))) || inside(touch, overlay.cx, overlay.cy) ||
        (selecting_region() && inside(touch, overlay.ax, overlay.ay)))
      continue;
    int score = area(meet(b, L.hl));
    if (score < best)
      L.hint = b, best = score;
  }
  return L;
}

static bool corners(const Layout *L) { return overlay.guides && L->hl.w >= 8 * L->unit && L->hl.h >= 8 * L->unit; }

static Box corner(const Layout *L, int i) {
  Box b = L->hl;
  int u = L->unit;
  return (Box){b.x + ((i & 1) ? b.w : 0) - 2 * u, b.y + ((i & 2) ? b.h : 0) - 2 * u, 4 * u, 4 * u};
}

static uint32_t pulse_color(uint32_t accent, unsigned strength) {
  uint32_t rb = (((accent & 0xff00ff) * (256 - strength) + 0xff00ff * strength) >> 8) & 0xff00ff;
  uint32_t g = (((accent & 0xff00) * (256 - strength) + 0xff00 * strength) >> 8) & 0xff00;
  return rb | g;
}

static void decorate(const Layout *L) {
  int u = picker.unit, px = text_px(), pad = 6 * u;
  if (!empty(L->hl)) {
    uint32_t accent = pulse_color(overlay.style.accent, L->pulse / 2);
    ring(L->hl, 2 * u, accent), ring(grow(L->hl, 2 * u), u, SHADOW);
    if (corners(L))
      for (int i = 0; i < 4; i++) {
        Box b = corner(L, i);
        ring(b, u, SHADOW), fill(b, accent);
      }
  } else if (overlay.guides) {
    fill((Box){L->screen.x, L->cy, L->screen.w, 1}, overlay.style.border);
    fill((Box){L->cx, L->screen.y, 1, L->screen.h}, overlay.style.border);
  }
  Box lp = L->loupe;
  if (!empty(lp) && !empty(meet(grow(lp, u), overlay.clip))) {
    pill(lp);
    int z = L->zoom, side = SAMPLES * z;
    int x = lp.x + (lp.w - side) / 2, y = lp.y + pad;
    if (z) {
      for (int j = 0; j < SAMPLES; j++)
        for (int i = 0; i < SAMPLES; i++) {
          int sx = L->cx + i - SAMPLES / 2, sy = L->cy + j - SAMPLES / 2;
          fill((Box){x + i * z, y + j * z, z, z}, inside(L->screen, sx, sy) ? pixel(sx, sy) : SHADOW);
        }
      Box center = {x + SAMPLES / 2 * z, y + SAMPLES / 2 * z, z, z};
      int edge = hi(1, lo(u, z / 2));
      ring(center, edge, 0xffffff), ring(grow(center, edge), edge, SHADOW);
    }
    if (L->label[0]) {
      int line = line_height(px), extra = L->swatch ? line + pad : 0;
      int tx = lp.x + (lp.w - text_width(L->label, px) - extra) / 2;
      int ty = y + (z ? side + 2 * pad : 0);
      if (L->swatch) {
        Box swatch = {tx, ty, line, line};
        fill(swatch, pixel(L->cx, L->cy)), ring(swatch, u, overlay.style.border);
      }
      text(tx + extra, ty, L->label, px, overlay.style.text);
    }
  }
  if (!empty(L->hint) && !empty(meet(grow(L->hint, u), overlay.clip))) {
    pill(L->hint);
    text(L->hint.x + pad, L->hint.y + pad, L->hint_text, px, overlay.style.text);
  }
}

void add_box(Boxes *l, Box b) {
  if (empty(b))
    return;
  for (int i = 0; i < l->n; i++) { // Merge regions only when their union costs no more pixels to repaint.
    Box u = unite(l->r[i], b), a = l->r[i];
    if ((long long)u.w * u.h <= (long long)a.w * a.h + (long long)b.w * b.h) {
      l->r[i] = l->r[--l->n];
      return add_box(l, u);
    }
  }
  if (l->n == 64) {
    for (int i = 1; i < 64; i++)
      l->r[0] = unite(l->r[0], l->r[i]);
    l->n = 1;
  }
  l->r[l->n++] = b;
}

void picker_damage(Box b) { add_box(&picker.damage, meet(b, (Box){0, 0, picker.width, picker.height})); }

static void damage_minus(Box a, Box b) {
  Box m = meet(a, b);
  if (empty(m))
    return picker_damage(a);
  picker_damage((Box){a.x, a.y, a.w, m.y - a.y}), picker_damage((Box){a.x, m.y + m.h, a.w, a.y + a.h - m.y - m.h});
  picker_damage((Box){a.x, m.y, m.x - a.x, m.h}), picker_damage((Box){m.x + m.w, m.y, a.x + a.w - m.x - m.w, m.h});
}

static void damage_layout(const Layout *L, const Layout *o) {
  if (!empty(L->hl)) {
    if (!same(L->hl, o->hl) || L->unit != o->unit || L->pulse != o->pulse) {
      damage_minus(grow(L->hl, 3 * L->unit), L->hl);
      if (corners(L))
        for (int i = 0; i < 4; i++)
          picker_damage(grow(corner(L, i), L->unit));
    }
  } else if (overlay.guides && (!empty(o->hl) || L->cx != o->cx || L->cy != o->cy || !same(L->screen, o->screen)))
    picker_damage((Box){L->screen.x, L->cy, L->screen.w, 1}), picker_damage((Box){L->cx, L->screen.y, 1, L->screen.h});
  if (!empty(L->loupe) && (!same(L->loupe, o->loupe) || L->cx != o->cx || L->cy != o->cy || L->zoom != o->zoom ||
                           L->scale != o->scale || !same(L->screen, o->screen) || strcmp(L->label, o->label)))
    picker_damage(grow(L->loupe, L->unit));
  if (!empty(L->hint) && (!same(L->hint, o->hint) || L->hint_text != o->hint_text || L->scale != o->scale))
    picker_damage(grow(L->hint, L->unit));
}

static void dim(uint32_t *o, const uint32_t *s,
                int n) { // Dimming scales each RGB channel to three eighths of its original brightness.
  for (int i = 0; i < n; i++)
    o[i] = (s[i] >> 2 & 0x3f3f3f) + (s[i] >> 3 & 0x1f1f1f);
}

void picker_draw(void) {
  Layout L = layout(), *old = &overlay.shown;
  if (!overlay.drawn)
    picker_damage((Box){0, 0, picker.width, picker.height});
  else {
    if (!same(old->hl, L.hl))
      damage_minus(old->hl, L.hl), damage_minus(L.hl, old->hl);
    damage_layout(old, &L), damage_layout(&L, old);
  }
  for (int i = 0; i < picker.damage.n; i++) {
    Box d = picker.damage.r[i];
    for (int y = d.y; y < d.y + d.h; y++) {
      size_t row = (size_t)y * picker.width;
      bool in = !empty(L.hl) && y >= L.hl.y && y < L.hl.y + L.hl.h;
      int a = d.x, b = d.x + d.w, h0 = in ? hi(a, lo(b, L.hl.x)) : b, h1 = in ? hi(h0, lo(b, L.hl.x + L.hl.w)) : b;
      dim(picker.pixels + row + a, overlay.bright + row + a, h0 - a);
      memcpy(picker.pixels + row + h0, overlay.bright + row + h0, (size_t)(h1 - h0) * 4);
      dim(picker.pixels + row + h1, overlay.bright + row + h1, b - h1);
    }
    overlay.clip = d;
    decorate(&L);
  }
  overlay.shown = L, overlay.drawn = true, picker.dirty = false;
}

uint32_t picker_color(void) { return pixel(overlay.cx, overlay.cy); }

static void picker_setting(const char *key, const char *value, void *context) {
  (void)context;
  if (!strcmp(key, "pst.picker_motion")) {
    if (!strcmp(value, "off") || !strcmp(value, "system"))
      overlay.motion = !strcmp(value, "system");
  } else if (!strcmp(key, "pst.picker_guides"))
    overlay.guides = imtools_config_int(value, 0, 1, overlay.guides);
  else if (!strcmp(key, "pst.picker_loupe"))
    overlay.loupe = imtools_config_int(value, 0, 1, overlay.loupe);
  else if (!strcmp(key, "pst.picker_hints"))
    overlay.hints = imtools_config_int(value, 0, 1, overlay.hints);
}

bool picker_open(Image frame, Box view, const Win *windows, int nwins, const Box *screens, int nscreens, PickMode mode,
                 bool cuts_windows) {
  picker = (Picker){.view = view, .width = frame.w, .height = frame.h, .scale = (double)frame.w / view.w};
  overlay.style = (PickerStyle){0x1c1c1e, 0x99999d, 0xffffff, 0x3d9bff};
  overlay.guides = overlay.loupe = overlay.hints = overlay.motion = true;
  imtools_config_load(picker_setting, NULL);
  size_t n = (size_t)frame.w * frame.h;
  overlay.bright = malloc(n * sizeof *overlay.bright);
  picker.pixels = malloc(n * sizeof *picker.pixels);
  if (!overlay.bright || !picker.pixels) {
    picker_close();
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    const uint8_t *p = frame.rgb + i * 3;
    overlay.bright[i] = (uint32_t)p[0] << 16 | p[1] << 8 | p[2];
  }
  overlay.mode = mode;
  overlay.cuts_windows = cuts_windows;
  overlay.wins = windows;
  overlay.nwins = nwins;
  for (int i = 0; i < nwins; i++)
    overlay.can_snap |= windows[i].r.w > 0;
  overlay.snap = overlay.can_snap;
  overlay.nscreens = lo(nscreens, sizeof overlay.screens / sizeof *overlay.screens);
  for (int i = 0; i < overlay.nscreens; i++)
    overlay.screens[i] = picker_box(screens[i]);
  picker_move(frame.w / 2, frame.h / 2);
  return true;
}

void picker_close(void) {
  free(overlay.font.pixels);
  free(overlay.bright);
  free(picker.pixels);
  memset(&overlay, 0, sizeof overlay);
  picker = (Picker){0};
}
