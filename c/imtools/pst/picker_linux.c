#if defined(__linux__) && (defined(HAVE_X11) || defined(HAVE_WAYLAND))
#define _GNU_SOURCE
#include "picker.h"
#include "../common/config.h"

#include <dlfcn.h>
#include <math.h>

#if defined(__ELF__)
#pragma weak dlopen
#pragma weak dlsym
#pragma weak dlclose
#endif

typedef struct _cairo cairo_t;
typedef struct _cairo_surface cairo_surface_t;
typedef struct _cairo_font_options cairo_font_options_t;
typedef struct _PangoLayout PangoLayout;
typedef struct _PangoFontDescription PangoFontDescription;
typedef struct {
  int x, y, width, height;
} PangoRectangle;
enum { RGB24 = 1, ANTIALIAS_GRAY = 2, PANGO_UNIT = 1024, FIRST_GLYPH = ' ' };

static struct {
  cairo_surface_t *(*cairo_image_surface_create)(int, int, int);
  cairo_surface_t *(*cairo_image_surface_create_for_data)(unsigned char *, int, int, int, int);
  int (*cairo_surface_status)(cairo_surface_t *);
  void (*cairo_surface_destroy)(cairo_surface_t *);
  void (*cairo_surface_flush)(cairo_surface_t *);
  cairo_t *(*cairo_create)(cairo_surface_t *);
  int (*cairo_status)(cairo_t *);
  void (*cairo_destroy)(cairo_t *);
  void (*cairo_set_source_rgb)(cairo_t *, double, double, double);
  void (*cairo_move_to)(cairo_t *, double, double);
  cairo_font_options_t *(*cairo_font_options_create)(void);
  void (*cairo_font_options_destroy)(cairo_font_options_t *);
  void (*cairo_font_options_set_antialias)(cairo_font_options_t *, int);
  void (*cairo_set_font_options)(cairo_t *, const cairo_font_options_t *);
  PangoLayout *(*pango_cairo_create_layout)(cairo_t *);
  void (*pango_cairo_show_layout)(cairo_t *, PangoLayout *);
  PangoFontDescription *(*pango_font_description_from_string)(const char *);
  int (*pango_font_description_get_size)(const PangoFontDescription *);
  int (*pango_font_description_get_size_is_absolute)(const PangoFontDescription *);
  void (*pango_font_description_set_absolute_size)(PangoFontDescription *, double);
  void (*pango_font_description_free)(PangoFontDescription *);
  void (*pango_layout_set_font_description)(PangoLayout *, const PangoFontDescription *);
  void (*pango_layout_set_text)(PangoLayout *, const char *, int);
  void (*pango_layout_get_pixel_extents)(PangoLayout *, PangoRectangle *, PangoRectangle *);
  void (*g_object_unref)(void *);
} text;

static char system_font[256] = "Sans 10";

static bool load_text(void) {
  static bool tried, ready;
  if (tried)
    return ready;
  tried = true;
  if (!dlopen || !dlsym || !dlclose)
    return false;
  void *library = dlopen("libpangocairo-1.0.so.0", RTLD_LAZY | RTLD_LOCAL);
  if (!library)
    return false;
#define LOAD(sym) ((text.sym = dlsym(library, #sym)) != NULL)
  ready = LOAD(cairo_image_surface_create) && LOAD(cairo_image_surface_create_for_data) && LOAD(cairo_surface_status) &&
          LOAD(cairo_surface_destroy) && LOAD(cairo_surface_flush) && LOAD(cairo_create) && LOAD(cairo_status) &&
          LOAD(cairo_destroy) && LOAD(cairo_set_source_rgb) && LOAD(cairo_move_to) && LOAD(cairo_font_options_create) &&
          LOAD(cairo_font_options_destroy) && LOAD(cairo_font_options_set_antialias) && LOAD(cairo_set_font_options) &&
          LOAD(pango_cairo_create_layout) && LOAD(pango_cairo_show_layout) &&
          LOAD(pango_font_description_from_string) && LOAD(pango_font_description_get_size) &&
          LOAD(pango_font_description_get_size_is_absolute) && LOAD(pango_font_description_set_absolute_size) &&
          LOAD(pango_font_description_free) && LOAD(pango_layout_set_font_description) && LOAD(pango_layout_set_text) &&
          LOAD(pango_layout_get_pixel_extents) && LOAD(g_object_unref);
#undef LOAD
  if (!ready)
    dlclose(library);
  return ready;
}

static bool picker_linux_font(PickerFont *font, double scale) {
  if (!load_text() || !isfinite(scale) || scale <= 0)
    return false;
  cairo_surface_t *probe = text.cairo_image_surface_create(RGB24, 1, 1);
  cairo_t *measure = text.cairo_create(probe);
  PangoLayout *layout = NULL;
  cairo_surface_t *atlas = NULL;
  cairo_t *draw = NULL;
  cairo_font_options_t *options = NULL;
  bool ok = false;
  if (text.cairo_status(measure))
    goto done;
  options = text.cairo_font_options_create();
  text.cairo_font_options_set_antialias(options, ANTIALIAS_GRAY);
  text.cairo_set_font_options(measure, options);
  layout = text.pango_cairo_create_layout(measure);
  PangoFontDescription *description = text.pango_font_description_from_string(system_font);
  if (!description || !layout) {
    if (description)
      text.pango_font_description_free(description);
    goto done;
  }
  double size = text.pango_font_description_get_size(description) / (double)PANGO_UNIT;
  if (size <= 0)
    size = 10;
  if (!text.pango_font_description_get_size_is_absolute(description))
    size *= 96. / 72;
  size = fmin(192., size * scale);
  text.pango_font_description_set_absolute_size(description, size * PANGO_UNIT);
  text.pango_layout_set_font_description(layout, description);
  text.pango_font_description_free(description);

  int cell = 0, top = 0, bottom = 0;
  int advances[PICKER_GLYPHS], offsets[PICKER_GLYPHS];
  for (int i = 0; i < PICKER_GLYPHS; i++) {
    const char glyph = FIRST_GLYPH + i;
    PangoRectangle ink, logical;
    text.pango_layout_set_text(layout, &glyph, 1);
    text.pango_layout_get_pixel_extents(layout, &ink, &logical);
    offsets[i] = -lo(0, ink.x);
    advances[i] = hi(1, hi(ink.x + ink.width, logical.width) + offsets[i]);
    cell = hi(cell, advances[i]);
    top = lo(top, ink.y);
    bottom = hi(bottom, hi(ink.y + ink.height, logical.y + logical.height));
  }
  int height = bottom - top;
  if (!picker_font_alloc(font, cell, height))
    goto done;
  atlas = text.cairo_image_surface_create_for_data((unsigned char *)font->pixels, RGB24, PICKER_GLYPHS * cell, height,
                                                   PICKER_GLYPHS * cell * 4);
  draw = text.cairo_create(atlas);
  if (text.cairo_status(draw))
    goto done;
  text.cairo_set_font_options(draw, options);
  text.cairo_set_source_rgb(draw, 1, 1, 1);
  for (int i = 0; i < PICKER_GLYPHS; i++) {
    const char glyph = FIRST_GLYPH + i;
    font->advance[i] = advances[i];
    text.pango_layout_set_text(layout, &glyph, 1);
    text.cairo_move_to(draw, i * cell + offsets[i], -top);
    text.pango_cairo_show_layout(draw, layout);
  }
  text.cairo_surface_flush(atlas);
  ok = !text.cairo_status(draw) && !text.cairo_surface_status(atlas);
done:
  if (options)
    text.cairo_font_options_destroy(options);
  if (draw)
    text.cairo_destroy(draw);
  if (atlas)
    text.cairo_surface_destroy(atlas);
  if (layout)
    text.g_object_unref(layout);
  text.cairo_destroy(measure);
  text.cairo_surface_destroy(probe);
  return ok;
}

typedef struct {
  double r, g, b, a;
} GtkColor;

static bool gtk_rgb(GtkColor c, uint32_t *out) {
  if (!(c.a >= .5) || !(c.r >= 0 && c.r <= 1 && c.g >= 0 && c.g <= 1 && c.b >= 0 && c.b <= 1))
    return false;
  *out = (uint32_t)lround(c.r * 255) << 16 | (uint32_t)lround(c.g * 255) << 8 | (uint32_t)lround(c.b * 255);
  return true;
}

static uint32_t mixed_border(uint32_t panel, uint32_t ink) {
  uint32_t result = 0;
  for (int shift = 0; shift <= 16; shift += 8)
    result |= (2 * ((panel >> shift) & 255) + ((ink >> shift) & 255)) / 3 << shift;
  return result;
}

static void gtk_style(PickerStyle *style) {
  if (!dlopen || !dlsym || !dlclose)
    return;
  void *library = dlopen("libgtk-3.so.0", RTLD_LAZY | RTLD_LOCAL);
  if (!library)
    return;
  struct {
    int (*gtk_init_check)(int *, char ***);
    void *(*gtk_settings_get_default)(void);
    void *(*gtk_window_new)(int);
    void (*gtk_widget_destroy)(void *);
    void *(*gtk_widget_get_style_context)(void *);
    int (*gtk_style_context_lookup_color)(void *, const char *, GtkColor *);
    void (*gtk_style_context_get_background_color)(void *, unsigned, GtkColor *);
    void (*gtk_style_context_get_color)(void *, unsigned, GtkColor *);
    void (*g_object_get)(void *, const char *, ...);
    void (*g_free)(void *);
  } gtk;
#define LOAD(sym) ((gtk.sym = dlsym(library, #sym)) != NULL)
  if (!LOAD(gtk_init_check) || !LOAD(gtk_settings_get_default) || !LOAD(gtk_window_new) || !LOAD(gtk_widget_destroy) ||
      !LOAD(gtk_widget_get_style_context) || !LOAD(gtk_style_context_lookup_color) ||
      !LOAD(gtk_style_context_get_background_color) || !LOAD(gtk_style_context_get_color) || !LOAD(g_object_get) ||
      !LOAD(g_free)) {
    dlclose(library);
    return;
  }
#undef LOAD
  // The toolkit is used for style lookup without displaying a GTK widget.
  bool restore_bridge = !getenv("NO_AT_BRIDGE") && !setenv("NO_AT_BRIDGE", "1", 0);
  if (!gtk.gtk_init_check(NULL, NULL))
    goto done;
  void *settings = gtk.gtk_settings_get_default();
  char *font = NULL;
  if (settings) {
    int animate = 1;
    gtk.g_object_get(settings, "gtk-font-name", &font, "gtk-enable-animations", &animate, NULL);
    picker_set_motion(animate != 0);
  }
  if (font && *font && strlen(font) < sizeof system_font)
    strcpy(system_font, font);
  gtk.g_free(font);
  void *window = gtk.gtk_window_new(0);
  if (!window)
    goto done;
  void *context = gtk.gtk_widget_get_style_context(window);
  if (context) {
    GtkColor c;
#define COLOR(name, dst) (gtk.gtk_style_context_lookup_color(context, name, &c) && gtk_rgb(c, dst))
    if (!(COLOR("window_bg_color", &style->panel) || COLOR("theme_bg_color", &style->panel))) {
      gtk.gtk_style_context_get_background_color(context, 0, &c);
      gtk_rgb(c, &style->panel);
    }
    if (!(COLOR("window_fg_color", &style->text) || COLOR("theme_fg_color", &style->text))) {
      gtk.gtk_style_context_get_color(context, 0, &c);
      gtk_rgb(c, &style->text);
    }
    if (!COLOR("borders", &style->border))
      style->border = mixed_border(style->panel, style->text);
    if (!COLOR("accent_bg_color", &style->accent))
      (void)COLOR("theme_selected_bg_color", &style->accent);
#undef COLOR
  }
  gtk.gtk_widget_destroy(window);
done:
  if (restore_bridge)
    unsetenv("NO_AT_BRIDGE");
}

static bool kde_rgb(const char *value, uint32_t *out) {
  unsigned r, g, b;
  if (sscanf(value, "%3u,%3u,%3u", &r, &g, &b) != 3 || r > 255 || g > 255 || b > 255)
    return false;
  *out = r << 16 | g << 8 | b;
  return true;
}

static void kde_style(PickerStyle *style) {
  char path[4096];
  const char *config = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
  int n = config && *config == '/' ? snprintf(path, sizeof path, "%s/kdeglobals", config)
          : home && *home          ? snprintf(path, sizeof path, "%s/.config/kdeglobals", home)
                                   : -1;
  if (n < 0 || (size_t)n >= sizeof path)
    return;
  FILE *file = imtools_config_open(path);
  if (!file)
    return;
  enum { OTHER, GENERAL, WINDOW, SELECTION, KDE } group = OTHER;
  char line[1024];
  while (fgets(line, sizeof line, file)) {
    char *s = imtools_trim(line);
    if (*s == '[') {
      group = !strcmp(s, "[General]")            ? GENERAL
              : !strcmp(s, "[Colors:Window]")    ? WINDOW
              : !strcmp(s, "[Colors:Selection]") ? SELECTION
              : !strcmp(s, "[KDE]")              ? KDE
                                                 : OTHER;
      continue;
    }
    char *value = strchr(s, '=');
    if (!value)
      continue;
    *value++ = 0;
    s = imtools_trim(s), value = imtools_trim(value);
    if (group == WINDOW && !strcmp(s, "BackgroundNormal"))
      kde_rgb(value, &style->panel);
    else if (group == WINDOW && !strcmp(s, "ForegroundNormal"))
      kde_rgb(value, &style->text);
    else if (group == SELECTION && !strcmp(s, "BackgroundNormal"))
      kde_rgb(value, &style->accent);
    else if (group == KDE && !strcmp(s, "AnimationDurationFactor")) {
      char *end;
      double duration = strtod(value, &end);
      if (end != value && !*end && duration == 0)
        picker_set_motion(false);
    } else if (group == GENERAL && !strcmp(s, "font")) {
      char *comma = strchr(value, ',');
      double points;
      if (comma && sscanf(comma + 1, "%lf", &points) == 1 && points > 0 && points <= 128) {
        *comma = 0;
        if (*value && strlen(value) + 16 < sizeof system_font)
          snprintf(system_font, sizeof system_font, "%s %.2f", value, points);
      }
    }
  }
  fclose(file);
  style->border = mixed_border(style->panel, style->text);
}

void picker_linux_style(void) {
  PickerStyle style = {.panel = 0xf6f6f6, .border = 0x969ba2, .text = 0x202124, .accent = 0x3584e4};
  gtk_style(&style);
  const char *desktop = getenv("XDG_CURRENT_DESKTOP");
  if (getenv("KDE_FULL_SESSION") || (desktop && (strcasestr(desktop, "kde") || strcasestr(desktop, "plasma"))))
    kde_style(&style);
  picker_set_style(style, picker_linux_font);
}
#endif
