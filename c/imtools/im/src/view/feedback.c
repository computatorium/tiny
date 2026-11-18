#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "feedback.h"
#include "paint_font.h"
#include "theme.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

enum { FEEDBACK_AUTO, FEEDBACK_STATIC, FEEDBACK_OFF };
static int mode, opacity, fade;
static uint64_t deadline, generation;
static char message[256];
static struct {
  uint32_t *pixels;
  int width, height, stride;
  unsigned theme;
  double scale;
  char text[sizeof message];
} chip;

static uint64_t clock_ms(void) {
#ifdef _WIN32
  return GetTickCount64();
#else
  struct timespec t = {0};
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000 + (unsigned)t.tv_nsec / 1000000;
#endif
}
void view_feedback_clear(void) {
  if (opacity)
    generation++;
  opacity = 0;
}
int view_feedback_current_mode(void) { return mode; }
void view_feedback_mode(const char *value) {
  if (!strcmp(value, "auto"))
    mode = FEEDBACK_AUTO;
  else if (!strcmp(value, "static"))
    mode = FEEDBACK_STATIC;
  else if (!strcmp(value, "off"))
    mode = FEEDBACK_OFF;
  view_feedback_clear();
}
void view_feedback_show(const char *text) {
  if (mode == FEEDBACK_OFF || !text || !*text)
    return;
  fade = mode == FEEDBACK_AUTO && !view_theme_reduced_motion();
  deadline = clock_ms() + (strlen(text) > 36 ? 3000 : 1800);
  if (opacity != 255 || strcmp(text, message))
    generation++;
  opacity = 255;
  snprintf(message, sizeof message, "%s", text);
}
int view_feedback_pending(void) { return opacity != 0; }
int view_feedback_tick(void) {
  if (!opacity)
    return 0;
  uint64_t now = clock_ms(), left = now < deadline ? deadline - now : 0;
  int next = left == 0 ? 0 : fade && left < 150 ? (int)(255 * left / 150) : 255;
  if (next == opacity)
    return 0;
  opacity = next;
  generation++;
  return 1;
}
ViewNotice view_feedback_notice(void) { return (ViewNotice){opacity ? message : NULL, generation, opacity}; }
static int prepare_chip(int stride, int height, double scale, const char *text) {
  unsigned theme = view_theme_revision();
  if (chip.pixels && chip.stride == stride && chip.height == height && chip.scale == scale && chip.theme == theme &&
      !strcmp(text, chip.text))
    return 1;
  if ((size_t)height > SIZE_MAX / sizeof *chip.pixels / (unsigned)stride)
    return 0;
  size_t count = (size_t)height * stride;
  uint32_t *pixels = realloc(chip.pixels, count * sizeof *pixels);
  if (!pixels)
    return 0;
  chip.pixels = pixels;
  const ViewTheme *colors = view_theme();
  for (size_t i = 0; i < count; i++)
    pixels[i] = colors->panel;
  struct paint_font font;
  paint_font_open(&font, pixels, stride, 0, height, scale);
  int pad = (int)lround(10 * scale);
  chip.width = (int)fmin(stride, paint_font_width(&font, text, PAINT_FONT_BUTTON) + 2. * pad);
  paint_font_draw(&font, pad, 0, chip.width - 2 * pad, height, text, PAINT_FONT_BUTTON, colors->text);
  paint_font_close(&font);
  int width = chip.width, edge = (int)fmax(1, round(scale));
  for (int y = 0; y < height; y++)
    for (int x = 0; x < width; x++)
      if (x < edge || y < edge || x >= width - edge || y >= height - edge)
        pixels[(size_t)y * stride + x] = colors->border;
  chip.stride = stride;
  chip.height = height;
  chip.theme = theme;
  chip.scale = scale;
  snprintf(chip.text, sizeof chip.text, "%s", text);
  return 1;
}
static uint32_t blend(uint32_t src, uint32_t dst, unsigned opacity) {
  unsigned rgb = 0;
  for (int shift = 0; shift <= 16; shift += 8)
    rgb |= ((((src >> shift & 255) * opacity + (dst >> shift & 255) * (255 - opacity) + 127) / 255) << shift);
  return rgb;
}
ViewRect view_feedback_draw(uint32_t *fb, int w, int h, double scale, ViewNotice notice) {
  if (!notice.text || !notice.opacity || w <= 0 || h <= 0)
    return (ViewRect){0};
  scale = fmax(1, fmin(scale, 8));
  int margin = (int)lround(8 * scale), height = (int)lround(27 * scale);
  int stride = (int)fmin(w - 2 * margin, lround(440 * scale));
  if (stride < 64 * scale || h < height + 2 * margin || !prepare_chip(stride, height, scale, notice.text))
    return (ViewRect){0};
  ViewRect box = {(w - chip.width) / 2, margin, chip.width, height};
  if (fb)
    for (int y = 0; y < height; y++) {
      uint32_t *dst = fb + (size_t)(box.y + y) * w + box.x;
      const uint32_t *src = chip.pixels + (size_t)y * stride;
      if (notice.opacity == 255)
        memcpy(dst, src, (size_t)box.w * 4);
      else
        for (int x = 0; x < box.w; x++)
          dst[x] = blend(src[x], dst[x], (unsigned)notice.opacity);
    }
  return box;
}
void view_feedback_close(void) {
  view_feedback_clear();
  free(chip.pixels);
  chip.pixels = NULL;
}
