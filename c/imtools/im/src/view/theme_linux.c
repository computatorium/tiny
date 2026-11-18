#if defined(__linux__)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__linux__) || defined(HAVE_X11) || defined(HAVE_WAYLAND)
#include "theme_linux.h"

static ViewTheme x11_variant(const ViewTheme *source, int dark) {
  if (source && source->dark == dark)
    return *source;
  ViewTheme theme = view_theme_base(dark);
  if (source) {
    theme.accent = source->accent;
    theme.selection = source->selection;
    theme.selection_text = view_theme_ink(theme.selection);
    theme.red = source->red;
    theme.orange = source->orange;
    theme.yellow = source->yellow;
    theme.green = source->green;
    theme.blue = source->blue;
    theme.purple = source->purple;
    theme.high_contrast = source->high_contrast;
  }
  return theme;
}

#if defined(__linux__)
#include "../../../common/config.h"
#include "theme_portal.h"

#include <ctype.h>
#include <dlfcn.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#if defined(__ELF__)
#pragma weak dlopen
#pragma weak dlsym
#pragma weak dlclose
#endif

typedef struct {
  double red, green, blue, alpha;
} GtkColor;

static struct {
  void *settings, *context;
  int (*gtk_init_check)(int *, char ***);
  void *(*gtk_settings_get_default)(void);
  void (*gtk_settings_reset_property)(void *, const char *);
  void *(*gtk_window_new)(int);
  void *(*gtk_widget_get_style_context)(void *);
  int (*gtk_style_context_lookup_color)(void *, const char *, GtkColor *);
  void (*gtk_style_context_get_background_color)(void *, unsigned, GtkColor *);
  void (*gtk_style_context_get_color)(void *, unsigned, GtkColor *);
  void (*g_object_get)(void *, const char *, ...);
  void (*g_object_set)(void *, const char *, ...);
  int (*g_main_context_iteration)(void *, int);
  void (*g_free)(void *);
} gtk;

typedef struct {
  void *object, *schema;
} Settings;

static struct {
  void *(*g_settings_schema_source_get_default)(void);
  void *(*g_settings_schema_source_lookup)(void *, const char *, int);
  int (*g_settings_schema_has_key)(void *, const char *);
  void *(*g_settings_new_full)(void *, void *, const char *);
  char *(*g_settings_get_string)(void *, const char *);
  int (*g_settings_get_boolean)(void *, const char *);
  void (*g_free)(void *);
} gio;

_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "dlsym pointer representation");
#define LOAD(api, function)                                                                                            \
  (memcpy(&api.function, &(void *){dlsym(library, #function)}, sizeof api.function), api.function != NULL)

static void load_settings(void) {
#if defined(__ELF__)
  if (!dlopen || !dlsym || !dlclose)
    return;
#endif
  void *library = dlopen("libgio-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
  if (!library)
    return;
  if (LOAD(gio, g_settings_schema_source_get_default) && LOAD(gio, g_settings_schema_source_lookup) &&
      LOAD(gio, g_settings_schema_has_key) && LOAD(gio, g_settings_new_full) && LOAD(gio, g_settings_get_string) &&
      LOAD(gio, g_settings_get_boolean) && LOAD(gio, g_free))
    return;
  memset(&gio, 0, sizeof gio);
  dlclose(library);
}

static Settings settings_open(const char *name) {
  void *source = gio.g_settings_schema_source_get_default ? gio.g_settings_schema_source_get_default() : NULL;
  void *schema = source ? gio.g_settings_schema_source_lookup(source, name, 1) : NULL;
  return (Settings){schema ? gio.g_settings_new_full(schema, NULL, NULL) : NULL, schema};
}

static int settings_has(Settings s, const char *key) {
  return s.object && gio.g_settings_schema_has_key(s.schema, key);
}

static void settings_string(Settings s, const char *key, char *out, size_t size) {
  *out = 0;
  if (settings_has(s, key)) {
    char *value = gio.g_settings_get_string(s.object, key);
    if (value && strlen(value) < size)
      strcpy(out, value);
    gio.g_free(value);
  }
}

static uint32_t gnome_accent(Settings desktop) {
  static const struct {
    const char *name;
    uint32_t color;
  } colors[] = {
      {"blue", 0x3584e4}, {"teal", 0x2190a4}, {"green", 0x3a944a},  {"yellow", 0xc88800}, {"orange", 0xed5b00},
      {"red", 0xe62d42},  {"pink", 0xd56199}, {"purple", 0x9141ac}, {"slate", 0x6f8396},
  };
  char name[32];
  settings_string(desktop, "accent-color", name, sizeof name);
  for (size_t i = 0; i < sizeof colors / sizeof *colors; i++)
    if (!strcmp(name, colors[i].name))
      return colors[i].color;
  return UINT32_MAX;
}

static void load_gtk(void) {
#if defined(__ELF__)
  if (!dlopen || !dlsym || !dlclose)
    return;
#endif
  void *library = dlopen("libgtk-3.so.0", RTLD_LAZY | RTLD_LOCAL);
  if (!library)
    return;
  if (!LOAD(gtk, gtk_init_check) || !LOAD(gtk, gtk_settings_get_default) || !LOAD(gtk, gtk_window_new) ||
      !LOAD(gtk, gtk_widget_get_style_context) || !LOAD(gtk, gtk_style_context_lookup_color) ||
      !LOAD(gtk, gtk_style_context_get_background_color) || !LOAD(gtk, gtk_style_context_get_color) ||
      !LOAD(gtk, g_object_get) || !LOAD(gtk, g_object_set) || !LOAD(gtk, g_main_context_iteration) ||
      !LOAD(gtk, g_free)) {
    memset(&gtk, 0, sizeof gtk);
    dlclose(library);
    return;
  }
  if (gtk.gtk_init_check(NULL, NULL)) {
    (void)LOAD(gtk, gtk_settings_reset_property);
    gtk.settings = gtk.gtk_settings_get_default();
    gtk.context = gtk.gtk_widget_get_style_context(gtk.gtk_window_new(0));
  }
}
#undef LOAD

static int has_name(const char *s, const char *name) {
  for (size_t n = strlen(name); s && *s; s++)
    if (!strncasecmp(s, name, n))
      return 1;
  return 0;
}

static int high_contrast_name(const char *name) {
  return has_name(name, "highcontrast") || has_name(name, "high-contrast") || has_name(name, "high contrast");
}

static int dark_name(const char *name) { return has_name(name, "dark") || has_name(name, "inverse"); }

static int dark_color(uint32_t color) { return view_theme_ink(color) == 0xffffff; }

static uint32_t rgb(unsigned r, unsigned g, unsigned b) { return (r << 16) | (g << 8) | b; }

static unsigned gtk_channel(double value) { return value >= 1 ? 255 : value > 0 ? (unsigned)(value * 255 + .5) : 0; }

static uint32_t gtk_rgb(GtkColor color) {
  return rgb(gtk_channel(color.red), gtk_channel(color.green), gtk_channel(color.blue));
}

static int gtk_color(const char *name, uint32_t *out) {
  GtkColor color;
  if (!gtk.gtk_style_context_lookup_color(gtk.context, name, &color) || color.alpha < .5)
    return 0;
  *out = gtk_rgb(color);
  return 1;
}

static void derived_colors(ViewTheme *theme) {
  theme->canvas = view_theme_mix(theme->panel, theme->dark ? 0 : 0xffffff, 24);
  theme->control = view_theme_mix(theme->panel, theme->text, 8);
  theme->border = view_theme_mix(theme->panel, theme->text, 40);
  theme->muted = view_theme_mix(theme->panel, theme->text, 72);
  theme->hover = view_theme_mix(theme->control, theme->text, 12);
}

static void copy_setting(char *out, size_t size, const char *value) {
  if (value && strlen(value) < size)
    strcpy(out, value);
}

static int read_gtk(ViewTheme *out, const char *name, int desired_dark, char *font, size_t size) {
  static int attempted, default_prefer_dark = -1, overridden_dark, overridden_name;
  if (!attempted) {
    attempted = 1;
    load_gtk();
  }
  if (!gtk.context || !gtk.settings)
    return 0;

  // GTK owns a separate display connection. Drain updates without blocking the viewer.
  for (int i = 0; i < 12 && gtk.g_main_context_iteration(NULL, 0); i++) {
  }
  char *current = NULL, *gtk_font = NULL;
  int prefer_dark = 0, animations = 1;
  gtk.g_object_get(gtk.settings, "gtk-theme-name", &current, "gtk-application-prefer-dark-theme", &prefer_dark,
                   "gtk-font-name", &gtk_font, "gtk-enable-animations", &animations, NULL);
  copy_setting(font, size, gtk_font);
  gtk.g_free(gtk_font);
  if (name && *name && !getenv("GTK_THEME") && (!current || strcmp(current, name))) {
    gtk.g_object_set(gtk.settings, "gtk-theme-name", name, NULL);
    overridden_name = 1;
    gtk.g_free(current);
    current = NULL;
    gtk.g_object_get(gtk.settings, "gtk-theme-name", &current, NULL);
  } else if ((!name || !*name) && overridden_name && gtk.gtk_settings_reset_property) {
    gtk.gtk_settings_reset_property(gtk.settings, "gtk-theme-name");
    overridden_name = 0;
    gtk.g_free(current);
    current = NULL;
    gtk.g_object_get(gtk.settings, "gtk-theme-name", &current, NULL);
  }
  if (default_prefer_dark < 0)
    default_prefer_dark = prefer_dark;
  if (desired_dark >= 0) {
    if (!overridden_dark || prefer_dark != desired_dark)
      gtk.g_object_set(gtk.settings, "gtk-application-prefer-dark-theme", desired_dark, NULL);
    overridden_dark = 1;
  } else if (overridden_dark) {
    if (gtk.gtk_settings_reset_property)
      gtk.gtk_settings_reset_property(gtk.settings, "gtk-application-prefer-dark-theme");
    else
      gtk.g_object_set(gtk.settings, "gtk-application-prefer-dark-theme", default_prefer_dark, NULL);
    overridden_dark = 0;
  }

  uint32_t panel;
  int valid = gtk_color("window_bg_color", &panel) || gtk_color("theme_bg_color", &panel);
  if (!valid) {
    GtkColor background;
    gtk.gtk_style_context_get_background_color(gtk.context, 0, &background);
    if (background.alpha >= .5) {
      panel = gtk_rgb(background);
      valid = 1;
    }
  }
  if (valid) {
    ViewTheme theme = view_theme_base(dark_color(panel));
    theme.high_contrast = high_contrast_name(current) || high_contrast_name(getenv("GTK_THEME"));
    theme.reduced_motion = !animations;
    theme.panel = panel;
    theme.text = view_theme_ink(panel);
    if (!gtk_color("window_fg_color", &theme.text) && !gtk_color("theme_fg_color", &theme.text)) {
      GtkColor text;
      gtk.gtk_style_context_get_color(gtk.context, 0, &text);
      if (text.alpha >= .5)
        theme.text = gtk_rgb(text);
    }
    derived_colors(&theme);
    if (!gtk_color("view_bg_color", &theme.control))
      gtk_color("theme_base_color", &theme.control);
    gtk_color("borders", &theme.border);
    if (!gtk_color("accent_bg_color", &theme.selection))
      gtk_color("theme_selected_bg_color", &theme.selection);
    theme.accent = theme.selection;
    gtk_color("accent_color", &theme.accent);
    theme.selection_text = view_theme_ink(theme.selection);
    if (!gtk_color("accent_fg_color", &theme.selection_text))
      gtk_color("theme_selected_fg_color", &theme.selection_text);
    gtk_color("error_color", &theme.red);
    gtk_color("warning_color", &theme.orange);
    gtk_color("success_color", &theme.green);
    gtk_color("blue_3", &theme.blue);
    theme.hover = view_theme_mix(theme.control, theme.text, 12);
    *out = theme;
  }
  gtk.g_free(current);
  return valid;
}

typedef struct {
  ViewTheme theme;
  char name[128], font[128];
  unsigned long roles;
  int accent_set, animations;
} KdeColors;

static char *trim(char *s) {
  while (isspace((unsigned char)*s))
    s++;
  char *end = s + strlen(s);
  while (end > s && isspace((unsigned char)end[-1]))
    *--end = 0;
  return s;
}

static FILE *open_theme_file(const char *path) {
  FILE *file = imtools_config_open(path);
  if (file) {
    struct stat st;
    if (fstat(fileno(file), &st) || st.st_size > 256 * 1024) {
      fclose(file);
      file = NULL;
    }
  }
  return file;
}

static void read_gtk_file(char *theme, size_t theme_size, char *font, size_t font_size, int *prefer_dark, int *motion) {
  const char *dir = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
  char path[4096];
  int n;
  if (dir && *dir == '/')
    n = snprintf(path, sizeof path, "%s/gtk-3.0/settings.ini", dir);
  else if (home && *home == '/')
    n = snprintf(path, sizeof path, "%s/.config/gtk-3.0/settings.ini", home);
  else
    return;
  if (n < 0 || n >= (int)sizeof path)
    return;
  FILE *file = open_theme_file(path);
  if (!file)
    return;
  char line[512];
  int settings = 0;
  for (int remaining = 512; remaining && fgets(line, sizeof line, file); remaining--) {
    char *key = trim(line);
    if (*key == '[') {
      settings = !strcmp(key, "[Settings]");
      continue;
    }
    char *equal = strchr(key, '=');
    if (!settings || !equal)
      continue;
    *equal = 0;
    key = trim(key);
    char *value = trim(equal + 1);
    if (!strcmp(key, "gtk-theme-name") && !*theme)
      copy_setting(theme, theme_size, value);
    else if (!strcmp(key, "gtk-font-name") && !*font)
      copy_setting(font, font_size, value);
    else if (!strcmp(key, "gtk-enable-animations"))
      *motion = !strcmp(value, "0") || !strcasecmp(value, "false");
    else if (!strcmp(key, "gtk-application-prefer-dark-theme")) {
      if (!strcmp(value, "1") || !strcasecmp(value, "true"))
        *prefer_dark = 1;
      else if (!strcmp(value, "0") || !strcasecmp(value, "false"))
        *prefer_dark = 0;
    }
  }
  fclose(file);
}

static void kde_font(char *out, size_t size, const char *value) {
  const char *comma = strchr(value, ',');
  if (!comma || comma == value)
    return;
  char *end;
  double points = strtod(comma + 1, &end);
  if (end == comma + 1 || (*end && *end != ',') || !(points > 0 && points <= 256))
    return;
  char font[128];
  int n = snprintf(font, sizeof font, "%.*s %.4g", (int)(comma - value), value, points);
  if (n > 0 && n < (int)sizeof font)
    copy_setting(out, size, font);
}

static int kde_color(const char *s, uint32_t *value) {
  unsigned channels[3];
  for (int i = 0; i < 3; i++) {
    char *end;
    unsigned long channel = strtoul(s, &end, 10);
    if (s == end || channel > 255 || (i < 2 && *end != ',') || (i == 2 && *end && *end != ','))
      return 0;
    channels[i] = (unsigned)channel;
    s = end + 1;
  }
  *value = rgb(channels[0], channels[1], channels[2]);
  return 1;
}

static void read_kde_file(KdeColors *colors, const char *path) {
  static const struct {
    const char *group, *key;
    size_t offset;
  } keys[] = {
#define ROLE(group, key, member) {group, key, offsetof(ViewTheme, member)}
      ROLE("Colors:Window", "BackgroundNormal", panel),
      ROLE("Colors:Window", "ForegroundNormal", text),
      ROLE("Colors:Window", "ForegroundInactive", muted),
      ROLE("Colors:View", "BackgroundNormal", canvas),
      ROLE("Colors:Button", "BackgroundNormal", control),
      ROLE("Colors:Selection", "BackgroundNormal", selection),
      ROLE("Colors:Selection", "ForegroundNormal", selection_text),
      ROLE("Colors:Window", "DecorationFocus", accent),
      ROLE("Colors:Window", "ForegroundNegative", red),
      ROLE("Colors:Window", "ForegroundNeutral", orange),
      ROLE("Colors:Window", "ForegroundPositive", green),
      ROLE("Colors:Window", "ForegroundLink", blue),
      ROLE("Colors:Window", "ForegroundVisited", purple),
#undef ROLE
  };
  FILE *file = open_theme_file(path);
  if (!file)
    return;
  char line[512], group[64] = "";
  for (int remaining = 512; remaining && fgets(line, sizeof line, file); remaining--) {
    char *s = trim(line);
    size_t n = strlen(s);
    if (n > 2 && s[0] == '[' && s[n - 1] == ']') {
      s[n - 1] = 0;
      snprintf(group, sizeof group, "%s", s + 1);
      continue;
    }
    if (!*group || *s == '#' || *s == ';')
      continue;
    char *equal = strchr(s, '=');
    if (!equal)
      continue;
    *equal = 0;
    char *key = trim(s), *value = trim(equal + 1);
    if (!strcmp(group, "KDE") && !strcmp(key, "AnimationDurationFactor")) {
      char *end;
      double factor = strtod(value, &end);
      if (end != value && !*end && factor >= 0)
        colors->animations = factor == 0 ? -1 : 1;
    } else if (!strcmp(group, "General")) {
      if (!strcmp(key, "ColorScheme") && strlen(value) < sizeof colors->name && !strchr(value, '/') &&
          strcmp(value, ".") && strcmp(value, ".."))
        strcpy(colors->name, value);
      else if (!strcmp(key, "AccentColor") && kde_color(value, &colors->theme.accent))
        colors->accent_set = 1;
      else if (!strcmp(key, "font"))
        kde_font(colors->font, sizeof colors->font, value);
    }
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
      if (strcmp(group, keys[i].group) || strcmp(key, keys[i].key) ||
          (keys[i].offset == offsetof(ViewTheme, accent) && colors->accent_set))
        continue;
      if (kde_color(value, (uint32_t *)((char *)&colors->theme + keys[i].offset)))
        colors->roles |= 1ul << i;
    }
  }
  fclose(file);
}

// Search XDG directories in priority order and stop at the first file with usable settings.
static void kde_search(KdeColors *colors, const char *dirs, const char *relative) {
  for (const char *s = dirs; s && *s;) {
    size_t len = strcspn(s, ":");
    char path[4096];
    if (*s == '/' && len < sizeof path &&
        snprintf(path, sizeof path, "%.*s/%s", (int)len, s, relative) < (int)sizeof path) {
      read_kde_file(colors, path);
      if (colors->roles || colors->name[0] || colors->font[0] || colors->accent_set || colors->animations)
        return;
    }
    s = s[len] ? s + len + 1 : NULL;
  }
}

static void kde_user_file(KdeColors *colors, const char *variable, const char *fallback, const char *relative) {
  const char *dir = getenv(variable), *home = getenv("HOME");
  char path[4096];
  int n;
  if (dir && *dir == '/')
    n = snprintf(path, sizeof path, "%s/%s", dir, relative);
  else if (home && *home == '/')
    n = snprintf(path, sizeof path, "%s/%s/%s", home, fallback, relative);
  else
    return;
  if (n > 0 && n < (int)sizeof path)
    read_kde_file(colors, path);
}

static void kde_scheme(KdeColors *colors, const char *name) {
  const char *dirs = getenv("XDG_DATA_DIRS");
  char relative[160];
  snprintf(relative, sizeof relative, "color-schemes/%s.colors", name);
  kde_user_file(colors, "XDG_DATA_HOME", ".local/share", relative);
  if (!colors->roles)
    kde_search(colors, dirs && *dirs ? dirs : "/usr/local/share:/usr/share", relative);
}

static int read_kde(ViewTheme *out, int desired_dark, char *font, size_t size, uint32_t *accent, int *contrast,
                    int *motion) {
  KdeColors global = {0}, system = {0}, scheme = {0};
  const char *dirs = getenv("XDG_CONFIG_DIRS");
  kde_search(&system, dirs && *dirs ? dirs : "/etc/xdg", "kdeglobals");
  kde_user_file(&global, "XDG_CONFIG_HOME", ".config", "kdeglobals");
  *motion = (global.animations ? global.animations : system.animations) < 0;
  copy_setting(font, size, global.font[0] ? global.font : system.font);
  const char *name = global.name[0] ? global.name : system.name[0] ? system.name : "BreezeLight";
  *contrast |= high_contrast_name(name);
  kde_scheme(&scheme, name);
  const KdeColors *sources[] = {&global, &system, &scheme};
  for (size_t i = 0; i < sizeof sources / sizeof *sources; i++)
    if (sources[i]->accent_set) {
      *accent = sources[i]->theme.accent;
      break;
    }
  uint32_t panel = 0;
  int found = 0;
  for (size_t i = 0; i < sizeof sources / sizeof *sources; i++) {
    if (sources[i]->roles & 1ul) {
      panel = sources[i]->theme.panel;
      found = 1;
      break;
    }
  }
  if (desired_dark >= 0 && (!found || dark_color(panel) != desired_dark)) {
    if (*accent == UINT32_MAX) {
      for (size_t i = 0; i < sizeof sources / sizeof *sources; i++) {
        if (sources[i]->roles & (1ul << 7)) {
          *accent = sources[i]->theme.accent;
          break;
        }
        if (sources[i]->roles & (1ul << 5)) {
          *accent = sources[i]->theme.selection;
          break;
        }
      }
    }
    name = desired_dark ? "BreezeDark" : "BreezeLight";
    scheme = (KdeColors){0};
    kde_scheme(&scheme, name);
    if (!desired_dark && !(scheme.roles & 1ul)) {
      name = "Breeze";
      kde_scheme(&scheme, name);
    }
    sources[0] = sources[1] = &scheme;
    panel = scheme.theme.panel;
    found = (scheme.roles & 1ul) && dark_color(panel) == desired_dark;
  }
  if (!found)
    return 0;
  ViewTheme theme = view_theme_base(dark_color(panel));
  theme.panel = panel;
  theme.text = view_theme_ink(panel);
#define TAKE(bit, member)                                                                                              \
  for (size_t i = 0; i < sizeof sources / sizeof *sources; i++)                                                        \
    if (sources[i]->roles & (1ul << (bit))) {                                                                          \
      theme.member = sources[i]->theme.member;                                                                         \
      break;                                                                                                           \
    }
  TAKE(1, text);
  derived_colors(&theme);
  TAKE(2, muted);
  TAKE(3, canvas);
  TAKE(4, control);
  TAKE(5, selection);
  theme.selection_text = view_theme_ink(theme.selection);
  TAKE(6, selection_text);
  theme.accent = theme.selection;
  TAKE(7, accent);
  for (size_t i = 0; i < sizeof sources / sizeof *sources; i++)
    if (sources[i]->accent_set) {
      theme.accent = sources[i]->theme.accent;
      break;
    }
  TAKE(8, red);
  TAKE(9, orange);
  TAKE(10, green);
  TAKE(11, blue);
  TAKE(12, purple);
#undef TAKE
  theme.hover = view_theme_mix(theme.control, theme.text, 12);
  *out = theme;
  return 1;
}

void view_theme_linux_resolve(ViewTheme *out, const ViewTheme *x11_base, const char *x11_theme, const char *x11_font) {
  const char *desktop = getenv("XDG_CURRENT_DESKTOP");
  if (!desktop || !*desktop)
    desktop = getenv("DESKTOP_SESSION");
  int kde = has_name(desktop, "kde") || has_name(desktop, "plasma") || (!desktop && getenv("KDE_FULL_SESSION"));
  int gnome = has_name(desktop, "gnome") || has_name(desktop, "unity");
  static int settings_loaded;
  static Settings interface, a11y;
  if (gnome && !settings_loaded) {
    settings_loaded = 1;
    load_settings();
    interface = settings_open("org.gnome.desktop.interface");
    a11y = settings_open("org.gnome.desktop.a11y.interface");
  }
  char scheme[32], configured[128], font[128], gtk_font[128] = "", plasma_font[128] = "";
  settings_string(interface, "color-scheme", scheme, sizeof scheme);
  settings_string(interface, "gtk-theme", configured, sizeof configured);
  settings_string(interface, "font-name", font, sizeof font);
  int gtk_prefer_dark = -1, gtk_motion = 0, kde_motion = 0, portal_motion = 0;
  read_gtk_file(configured, sizeof configured, font, sizeof font, &gtk_prefer_dark, &gtk_motion);
  const char *theme_name = x11_theme && *x11_theme ? x11_theme : configured;
  int portal_scheme = 0, contrast = 0;
  uint32_t accent = gnome_accent(interface), kde_accent = UINT32_MAX;
  view_theme_portal_read(&portal_scheme, &contrast, &accent, &portal_motion);
  ViewAppearance mode = view_theme_mode();
  int desired_dark = mode != VIEW_APPEARANCE_SYSTEM    ? mode == VIEW_APPEARANCE_DARK
                     : portal_scheme                   ? portal_scheme == 1
                     : !strcmp(scheme, "prefer-dark")  ? 1
                     : !strcmp(scheme, "prefer-light") ? 0
                                                       : -1;
  contrast |= high_contrast_name(getenv("GTK_THEME")) || high_contrast_name(theme_name);
  contrast |= settings_has(a11y, "high-contrast") && gio.g_settings_get_boolean(a11y.object, "high-contrast");

  ViewTheme native;
  int have_native =
      kde && read_kde(&native, desired_dark, plasma_font, sizeof plasma_font, &kde_accent, &contrast, &kde_motion);
  const char *gtk_override = getenv("GTK_THEME");
  if (!have_native && (!x11_base || *theme_name || (gtk_override && *gtk_override)))
    have_native =
        read_gtk(&native, theme_name, desired_dark >= 0 ? desired_dark : gtk_prefer_dark, gtk_font, sizeof gtk_font);

  int dark = desired_dark >= 0 ? desired_dark
             : have_native     ? native.dark
             : x11_base        ? x11_base->dark
                               : gtk_prefer_dark == 1 || dark_name(getenv("GTK_THEME")) || dark_name(theme_name);
  if (have_native && native.dark == dark)
    *out = native;
  else
    *out = x11_variant(x11_base, dark);

  out->high_contrast |= contrast || (have_native && native.high_contrast);
  out->reduced_motion = portal_motion || kde_motion || gtk_motion || (have_native && native.reduced_motion) ||
                        (settings_has(interface, "enable-animations") &&
                         !gio.g_settings_get_boolean(interface.object, "enable-animations"));
  if (out->high_contrast) {
    out->text = out->muted = out->border = dark ? 0xffffff : 0;
    out->selection_text = view_theme_ink(out->selection);
  }
  if (accent == UINT32_MAX)
    accent = kde_accent;
  if (accent != UINT32_MAX) {
    out->accent = out->selection = accent;
    out->selection_text = view_theme_ink(accent);
  }
  view_theme_set_font(plasma_font[0] ? plasma_font : x11_font && *x11_font ? x11_font : font[0] ? font : gtk_font);
}
#else
void view_theme_linux_resolve(ViewTheme *out, const ViewTheme *x11_base, const char *x11_theme, const char *x11_font) {
  (void)x11_theme;
  ViewAppearance mode = view_theme_mode();
  int dark = mode == VIEW_APPEARANCE_SYSTEM ? x11_base && x11_base->dark : mode == VIEW_APPEARANCE_DARK;
  *out = x11_variant(x11_base, dark);
  view_theme_set_font(x11_font);
}
#endif
#endif
