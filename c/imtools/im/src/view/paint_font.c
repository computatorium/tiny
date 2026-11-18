#include "paint_font.h"
#include "../../../common/glyph.h"
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>

#if defined(HAVE_PANGOCAIRO) || defined(__APPLE__) || defined(_WIN32)
static const double font_px[] = {12, 15, 13, 13};
#endif
static const double bitmap_scale[] = {1.25, 1.6, 1.55, 1.5};

#if defined(HAVE_PANGOCAIRO)
#include "theme.h"
#include <pango/pangocairo.h>

struct native_font {
  cairo_surface_t *surface;
  cairo_t *context;
  PangoLayout *layout;
  PangoFontDescription *description;
  PangoWeight weight;
};

static void native_close(struct native_font *font) {
  pango_font_description_free(font->description);
  g_object_unref(font->layout);
  cairo_destroy(font->context);
  cairo_surface_destroy(font->surface);
  free(font);
}

static void *native_open(const struct paint_font *font) {
  struct native_font *native = malloc(sizeof *native);
  if (!native)
    return NULL;
  native->surface = cairo_image_surface_create_for_data((unsigned char *)font->pixels, CAIRO_FORMAT_RGB24, font->w,
                                                        font->h, font->w * 4);
  native->context = cairo_create(native->surface);
  if (cairo_status(native->context) != CAIRO_STATUS_SUCCESS) {
    cairo_destroy(native->context);
    cairo_surface_destroy(native->surface);
    free(native);
    return NULL;
  }
  cairo_font_options_t *options = cairo_font_options_create();
  cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
  cairo_set_font_options(native->context, options);
  cairo_font_options_destroy(options);
  native->layout = pango_cairo_create_layout(native->context);
  native->description = pango_font_description_from_string(view_theme_font());
  native->weight = pango_font_description_get_weight(native->description);
  pango_layout_set_single_paragraph_mode(native->layout, 1);
  pango_layout_set_ellipsize(native->layout, PANGO_ELLIPSIZE_END);
  return native;
}

static int prepare_text(const struct paint_font *font, const char *label, enum paint_font_size size) {
  struct native_font *native = font->native;
  if (!g_utf8_validate(label, -1, NULL))
    return 0;
  pango_font_description_set_absolute_size(native->description, font_px[size] * font->scale * PANGO_SCALE);
  PangoWeight weight =
      size == PAINT_FONT_VALUE && native->weight < PANGO_WEIGHT_MEDIUM ? PANGO_WEIGHT_MEDIUM : native->weight;
  pango_font_description_set_weight(native->description, weight);
  pango_layout_set_font_description(native->layout, native->description);
  pango_layout_set_text(native->layout, label, -1);
  return 1;
}

static int native_draw(const struct paint_font *font, int x, int y, int w, int h, const char *label,
                       enum paint_font_size size, uint32_t rgb) {
  struct native_font *native = font->native;
  if (w > INT_MAX / PANGO_SCALE || !prepare_text(font, label, size))
    return 0;
  pango_layout_set_width(native->layout, w * PANGO_SCALE);
  pango_layout_set_alignment(native->layout, font->left_aligned ? PANGO_ALIGN_LEFT : PANGO_ALIGN_CENTER);
  PangoRectangle logical;
  pango_layout_get_pixel_extents(native->layout, NULL, &logical);
  cairo_t *cr = native->context;
  cairo_surface_mark_dirty_rectangle(native->surface, x, y, w, h);
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  cairo_move_to(cr, x, y + (h - logical.height) * .5 - logical.y);
  cairo_set_source_rgb(cr, (rgb >> 16) / 255., (rgb >> 8 & 255) / 255., (rgb & 255) / 255.);
  pango_cairo_show_layout(cr, native->layout);
  cairo_restore(cr);
  cairo_surface_flush(native->surface);
  return 1;
}

#elif defined(__APPLE__)
#include <CoreText/CoreText.h>

struct native_font {
  CGContextRef context;
  CTFontRef fonts[PAINT_FONT_COUNT];
};

static void native_close(struct native_font *font) {
  for (int i = 0; i < PAINT_FONT_COUNT; i++)
    if (font->fonts[i])
      CFRelease(font->fonts[i]);
  CGContextRelease(font->context);
  free(font);
}

static void *native_open(const struct paint_font *font) {
  struct native_font *native = calloc(1, sizeof *native);
  if (!native)
    return NULL;
  CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
  if (colors) {
    native->context = CGBitmapContextCreate(font->pixels, font->w, font->h, 8, (size_t)font->w * 4, colors,
                                            kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Host);
    CGColorSpaceRelease(colors);
  }
  if (!native->context) {
    free(native);
    return NULL;
  }
  CGContextSetShouldSmoothFonts(native->context, false);
  CGContextSetTextMatrix(native->context, CGAffineTransformIdentity);
  return native;
}

static CTLineRef make_line(CFStringRef label, CTFontRef font) {
  const void *keys[] = {kCTFontAttributeName, kCTForegroundColorFromContextAttributeName};
  const void *values[] = {font, kCFBooleanTrue};
  CFDictionaryRef attrs =
      CFDictionaryCreate(NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  if (!attrs)
    return NULL;
  CFAttributedStringRef text = CFAttributedStringCreate(NULL, label, attrs);
  CFRelease(attrs);
  if (!text)
    return NULL;
  CTLineRef line = CTLineCreateWithAttributedString(text);
  CFRelease(text);
  return line;
}

static int native_draw(const struct paint_font *font, int x, int y, int w, int h, const char *label,
                       enum paint_font_size size, uint32_t rgb) {
  struct native_font *native = font->native;
  if (!native->fonts[size]) {
    CTFontUIFontType role = size == PAINT_FONT_VALUE ? kCTFontUIFontEmphasizedSystem : kCTFontUIFontSystem;
    native->fonts[size] = CTFontCreateUIFontForLanguage(role, font_px[size] * font->scale, NULL);
  }
  if (!native->fonts[size])
    return 0;
  CFStringRef string = CFStringCreateWithCString(NULL, label, kCFStringEncodingUTF8);
  if (!string)
    return 0;
  CTLineRef line = make_line(string, native->fonts[size]);
  CFRelease(string);
  if (!line)
    return 0;
  if (CTLineGetTypographicBounds(line, NULL, NULL, NULL) > w) {
    CTLineRef token = make_line(CFSTR("\u2026"), native->fonts[size]);
    CTLineRef truncated = token ? CTLineCreateTruncatedLine(line, w, kCTLineTruncationEnd, token) : NULL;
    if (token)
      CFRelease(token);
    CFRelease(line);
    if (!truncated)
      return 0;
    line = truncated;
  }
  CGFloat ascent = 0, descent = 0;
  double width = CTLineGetTypographicBounds(line, &ascent, &descent, NULL);
  CGContextRef context = native->context;
  int lower = font->h - y - h;
  CGContextSaveGState(context);
  CGContextClipToRect(context, CGRectMake(x, lower, w, h));
  CGContextSetRGBFillColor(context, (rgb >> 16) / 255., (rgb >> 8 & 255) / 255., (rgb & 255) / 255., 1);
  CGContextSetTextPosition(context, x + (font->left_aligned ? 0 : (w - width) * .5),
                           lower + (h - ascent + descent) * .5);
  CTLineDraw(line, context);
  CGContextRestoreGState(context);
  CFRelease(line);
  return 1;
}

#elif defined(_WIN32)
#include <windows.h>

struct native_font {
  HDC dc;
  HBITMAP bitmap;
  HGDIOBJ original_bitmap, original_font;
  uint32_t *pixels;
  HFONT fonts[PAINT_FONT_COUNT];
};

static void native_close(struct native_font *font) {
  if (font->original_font)
    SelectObject(font->dc, font->original_font);
  if (font->original_bitmap)
    SelectObject(font->dc, font->original_bitmap);
  for (int i = 0; i < PAINT_FONT_COUNT; i++)
    if (font->fonts[i])
      DeleteObject(font->fonts[i]);
  if (font->bitmap)
    DeleteObject(font->bitmap);
  if (font->dc)
    DeleteDC(font->dc);
  free(font);
}

static void *native_open(const struct paint_font *font) {
  struct native_font *native = calloc(1, sizeof *native);
  if (!native)
    return NULL;
  native->dc = CreateCompatibleDC(NULL);
  BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER),
                                   .biWidth = font->w,
                                   .biHeight = -font->h,
                                   .biPlanes = 1,
                                   .biBitCount = 32,
                                   .biCompression = BI_RGB}};
  void *pixels = NULL;
  if (native->dc)
    native->bitmap = CreateDIBSection(native->dc, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
  if (native->bitmap)
    native->original_bitmap = SelectObject(native->dc, native->bitmap);
  if (!native->original_bitmap || native->original_bitmap == HGDI_ERROR) {
    native->original_bitmap = NULL;
    native_close(native);
    return NULL;
  }
  native->pixels = pixels;
  SetBkMode(native->dc, TRANSPARENT);
  LOGFONTW face = {0};
  NONCLIENTMETRICSW metrics = {.cbSize = sizeof metrics};
  if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0))
    face = metrics.lfMessageFont;
  else
    GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof face, &face);
  face.lfWidth = 0;
  face.lfQuality = ANTIALIASED_QUALITY;
  for (int i = 0; i < PAINT_FONT_COUNT; i++) {
    face.lfHeight = -(LONG)lround(font_px[i] * font->scale);
    face.lfWeight = i == PAINT_FONT_VALUE ? FW_SEMIBOLD : FW_NORMAL;
    native->fonts[i] = CreateFontIndirectW(&face);
  }
  return native;
}

static int native_draw(const struct paint_font *font, int x, int y, int w, int h, const char *label,
                       enum paint_font_size size, uint32_t rgb) {
  struct native_font *native = font->native;
  if (!native->fonts[size])
    return 0;
  HGDIOBJ previous = SelectObject(native->dc, native->fonts[size]);
  if (!previous || previous == HGDI_ERROR)
    return 0;
  if (!native->original_font)
    native->original_font = previous;
  WCHAR local[128], *wide = local;
  int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, label, -1, local, sizeof local / sizeof *local);
  if (!length) {
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
      return 0;
    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, label, -1, NULL, 0);
    if (needed <= 0 || !(wide = malloc((size_t)needed * sizeof *wide)))
      return 0;
    length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, label, -1, wide, needed);
    if (!length) {
      free(wide);
      return 0;
    }
  }
  for (int row = y; row < y + h; row++) {
    size_t offset = (size_t)row * font->w + x;
    memcpy(native->pixels + offset, font->pixels + offset, (size_t)w * 4);
  }
  SetTextColor(native->dc, RGB(rgb >> 16, rgb >> 8 & 255, rgb & 255));
  RECT rect = {x, y, x + w, y + h};
  UINT align = font->left_aligned ? DT_LEFT : DT_CENTER;
  int drawn = DrawTextW(native->dc, wide, length - 1, &rect,
                        DT_SINGLELINE | DT_END_ELLIPSIS | align | DT_VCENTER | DT_NOPREFIX);
  if (wide != local)
    free(wide);
  if (!drawn)
    return 0;
  GdiFlush();
  for (int row = y; row < y + h; row++) {
    size_t offset = (size_t)row * font->w + x;
    memcpy(font->pixels + offset, native->pixels + offset, (size_t)w * 4);
  }
  return 1;
}
#endif

static uint32_t glyph_pixel(uint32_t fg, uint32_t bg, unsigned coverage) {
  uint32_t rgb = 0;
  for (int c = 0; c < 3; c++, fg >>= 8, bg >>= 8)
    rgb |= ((fg & 255) * coverage + (bg & 255) * (35 - coverage) + 17) / 35 << (8 * c);
  return rgb;
}

static size_t text_chars(const char *label) {
  size_t count = 0;
  for (const unsigned char *p = (const unsigned char *)label; *p; p++)
    count += (*p & 0xc0) != 0x80;
  return count;
}

int paint_font_width(const struct paint_font *font, const char *label, enum paint_font_size size) {
#ifdef HAVE_PANGOCAIRO
  if (font->native && prepare_text(font, label, size)) {
    struct native_font *native = font->native;
    int width;
    pango_layout_set_width(native->layout, -1);
    pango_layout_get_pixel_size(native->layout, &width, NULL);
    return width;
  }
#elif defined(__APPLE__)
  struct native_font *native = font->native;
  if (native) {
    if (!native->fonts[size]) {
      CTFontUIFontType role = size == PAINT_FONT_VALUE ? kCTFontUIFontEmphasizedSystem : kCTFontUIFontSystem;
      native->fonts[size] = CTFontCreateUIFontForLanguage(role, font_px[size] * font->scale, NULL);
    }
    CFStringRef string = CFStringCreateWithCString(NULL, label, kCFStringEncodingUTF8);
    CTLineRef line = string && native->fonts[size] ? make_line(string, native->fonts[size]) : NULL;
    if (string)
      CFRelease(string);
    if (line) {
      double width = CTLineGetTypographicBounds(line, NULL, NULL, NULL);
      CFRelease(line);
      return (int)fmin(INT_MAX, ceil(width));
    }
  }
#elif defined(_WIN32)
  struct native_font *native = font->native;
  WCHAR wide[512];
  int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, label, -1, wide, sizeof wide / sizeof *wide);
  if (native && native->fonts[size] && n > 0) {
    HGDIOBJ old = SelectObject(native->dc, native->fonts[size]);
    if (old && old != HGDI_ERROR) {
      SIZE extent;
      int ok = GetTextExtentPoint32W(native->dc, wide, n - 1, &extent);
      SelectObject(native->dc, old);
      if (ok)
        return extent.cx;
    }
  }
#endif
  double scale = bitmap_scale[size] * font->scale;
  size_t chars = text_chars(label);
  if (!chars)
    return 0;
  double width = (chars - 1) * (double)lround(6 * scale) + lround(5 * scale);
  return width > INT_MAX ? INT_MAX : (int)width;
}

static void bitmap_draw(const struct paint_font *font, int x, int y, int w, int h, const char *label,
                        enum paint_font_size size, uint32_t rgb) {
  double scale = bitmap_scale[size] * font->scale;
  int glyph_w = (int)lround(5 * scale), glyph_h = (int)lround(7 * scale), advance = (int)lround(6 * scale);
  if (w < glyph_w || h < glyph_h || glyph_w < 5 || glyph_h < 7)
    return;
  int max = (w - glyph_w) / advance + 1;
  size_t count = text_chars(label);
  int chars = count > (size_t)max ? max : (int)count;
  if (!font->left_aligned)
    x += (w - (chars - 1) * advance - glyph_w) / 2;
  y += (h - glyph_h) / 2;
  for (int i = 0; i < chars && *label; i++, x += advance) {
    unsigned char ch = (unsigned char)*label++;
    if (ch >= 0xc0)
      while (((unsigned char)*label & 0xc0) == 0x80)
        label++;
    if (count > (size_t)chars && i >= chars - 3)
      ch = '.';
    const uint8_t *glyph = imtools_glyph((char)ch);
    if (!glyph && ch != ' ')
      glyph = imtools_glyph('?');
    if (!glyph)
      continue;
    for (int j = 0; j < glyph_h; j++) {
      uint32_t *line = font->pixels + (size_t)(y + j) * font->w + x;
      int row = j * 7 / glyph_h, above = (row + 1) * glyph_h - j * 7;
      if (above > 7)
        above = 7;
      int upper = glyph[row], lower = above == 7 ? 0 : glyph[row + 1];
      for (int k = 0; k < glyph_w; k++) {
        int column = k * 5 / glyph_w, left = (column + 1) * glyph_w - k * 5;
        if (left > 5)
          left = 5;
        int mask = 16 >> column;
        // A destination pixel covers at most two glyph rows and columns.
        unsigned area = (upper & mask ? above * left : 0) + (upper & (mask >> 1) ? above * (5 - left) : 0) +
                        (lower & mask ? (7 - above) * left : 0) + (lower & (mask >> 1) ? (7 - above) * (5 - left) : 0);
        if (area)
          line[k] = area == 35 ? rgb : glyph_pixel(rgb, line[k], area);
      }
    }
  }
}

void paint_font_open(struct paint_font *font, uint32_t *pixels, int w, int top, int h, double scale) {
  *font = (struct paint_font){.pixels = pixels + (size_t)top * w, .w = w, .top = top, .h = h, .scale = scale};
#if defined(HAVE_PANGOCAIRO) || defined(__APPLE__) || defined(_WIN32)
  font->native = native_open(font);
#endif
}

void paint_font_draw(struct paint_font *font, int x, int y, int w, int h, const char *label, enum paint_font_size size,
                     uint32_t rgb) {
  y -= font->top;
  if (!label || !*label || w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > font->w || y + h > font->h)
    return;
#if defined(HAVE_PANGOCAIRO) || defined(__APPLE__) || defined(_WIN32)
  if (font->native && native_draw(font, x, y, w, h, label, size, rgb)) {
    for (int row = y; row < y + h; row++) {
      uint32_t *p = font->pixels + (size_t)row * font->w + x;
      for (int column = 0; column < w; column++)
        p[column] &= 0x00ffffff;
    }
    return;
  }
#endif
  bitmap_draw(font, x, y, w, h, label, size, rgb);
}

void paint_font_close(struct paint_font *font) {
#if defined(HAVE_PANGOCAIRO) || defined(__APPLE__) || defined(_WIN32)
  if (font->native)
    native_close(font->native);
#else
  (void)font;
#endif
}
