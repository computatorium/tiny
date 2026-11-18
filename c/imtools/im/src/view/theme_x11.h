#ifndef IM_VIEW_THEME_X11_H
#define IM_VIEW_THEME_X11_H
#include "theme_linux.h"
#include "../../../common/config.h"
#include <X11/Xresource.h>
#include <ctype.h>
#include <limits.h>
#include <strings.h>
#include <sys/stat.h>

typedef struct {
  Display *display;
  Window root, owner;
  Atom manager, selection, settings, screen_resources;
  int screen, changed, reduced_motion;
  ViewTheme base;
  int has_base;
  char name[128], font[256];
  uint64_t files;
} XTheme;

static unsigned char *theme_property(Display *d, Window w, Atom key, Atom type, unsigned long *len) {
  Atom actual;
  int format;
  unsigned long rest;
  unsigned char *p = NULL;
  *len = 0;
  if (!w || XGetWindowProperty(d, w, key, 0, 262144, False, type, &actual, &format, len, &rest, &p) != Success ||
      actual != type || format != 8 || rest) {
    XFree(p);
    return NULL;
  }
  return p;
}

static int xrgb(Display *d, const char *s, uint32_t *rgb) {
  XColor color;
  if (!s || !*s || !XParseColor(d, DefaultColormap(d, DefaultScreen(d)), s, &color))
    return 0;
  *rgb = ((uint32_t)(color.red >> 8) << 16) | (color.green & 0xff00) | (color.blue >> 8);
  return 1;
}

enum {
  XT_BG,
  XT_FG,
  XT_ACCENT,
  XT_SELECTED,
  XT_SELECTED_TEXT,
  XT_BORDER,
  XT_RED,
  XT_GREEN,
  XT_YELLOW,
  XT_BLUE,
  XT_PURPLE,
  XT_COUNT
};
typedef struct {
  uint32_t rgb[XT_COUNT];
  unsigned set;
} XThemeColors;

static void xcolor_set(XThemeColors *colors, Display *d, int role, const char *s) {
  if (xrgb(d, s, &colors->rgb[role]))
    colors->set |= 1u << role;
}

static const struct {
  const char *name;
  int role;
} twm_keys[] = {
    {"MenuBackground", XT_BG},
    {"MenuForeground", XT_FG},
    {"MenuTitleBackground", XT_SELECTED},
    {"MenuTitleForeground", XT_SELECTED_TEXT},
    {"MenuBorderColor", XT_BORDER},
    {"BorderColor", XT_ACCENT},
};

static int twm_colors(XTheme *x, XThemeColors *colors, const char *path) {
  struct stat st;
  if (stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size > 1024 * 1024)
    return 0;
  FILE *file = imtools_config_open(path);
  if (!file)
    return 0;
  char line[1024], key[64], value[256];
  int depth = 0, color_depth = 0, pending = 0;
  while (fgets(line, sizeof line, file)) {
    char *s = line;
    while (isspace((unsigned char)*s))
      s++;
    if (*s == '#')
      continue;
    if (!depth && !strncasecmp(s, "color", 5) && (s[5] == '{' || isspace((unsigned char)s[5])))
      pending = 1;
    if (color_depth && depth == color_depth && sscanf(s, "%63s \"%255[^\"]\"", key, value) == 2) {
      for (size_t i = 0; i < sizeof twm_keys / sizeof *twm_keys; i++)
        if (!strcasecmp(key, twm_keys[i].name))
          xcolor_set(colors, x->display, twm_keys[i].role, value);
    }
    if (!depth && sscanf(s, "%63s \"%255[^\"]\"", key, value) == 2 && !strcasecmp(key, "MenuFont") && value[0] != '-')
      snprintf(x->font, sizeof x->font, "%s", !strcasecmp(value, "fixed") ? "Monospace" : value);
    int quoted = 0;
    for (; *s; s++) {
      if (*s == '"')
        quoted = !quoted;
      if (quoted)
        continue;
      if (*s == '#')
        break;
      if (*s == '{') {
        depth++;
        if (pending)
          color_depth = depth, pending = 0;
      } else if (*s == '}' && depth) {
        if (depth == color_depth)
          color_depth = 0;
        depth--;
      }
    }
  }
  fclose(file);
  return 1;
}

static void read_twm(XTheme *x, XThemeColors *colors) {
  const char *session = getenv("XDG_CURRENT_DESKTOP"), *home = getenv("HOME");
  if (!session || !*session)
    session = getenv("DESKTOP_SESSION");
  int known = session && (!strcasecmp(session, "twm") || !strcasecmp(session, "ctwm"));
  if (!known && (x->owner || (session && *session)))
    return;
  char path[4096];
  if (home && snprintf(path, sizeof path, "%s/.twmrc.%d", home, x->screen) < (int)sizeof path &&
      twm_colors(x, colors, path))
    return;
  if (home && snprintf(path, sizeof path, "%s/.twmrc", home) < (int)sizeof path && twm_colors(x, colors, path))
    return;
  if (known && !twm_colors(x, colors, "/etc/X11/twm/system.twmrc"))
    twm_colors(x, colors, "/usr/share/X11/twm/system.twmrc");
}

static void resource_colors(XTheme *x, XThemeColors *colors) {
  static const struct {
    const char *key, *class;
    int role;
  } names[] = {
      {"im.background", "Im.Background", XT_BG},
      {"im.foreground", "Im.Foreground", XT_FG},
      {"im.selectBackground", "Im.SelectBackground", XT_SELECTED},
      {"im.selectForeground", "Im.SelectForeground", XT_SELECTED_TEXT},
      {"im.borderColor", "Im.BorderColor", XT_BORDER},
      {"im.color1", "Im.Color1", XT_RED},
      {"im.color2", "Im.Color2", XT_GREEN},
      {"im.color3", "Im.Color3", XT_YELLOW},
      {"im.color4", "Im.Color4", XT_BLUE},
      {"im.color5", "Im.Color5", XT_PURPLE},
      {"im.accentColor", "Im.AccentColor", XT_ACCENT},
  };
  unsigned long len;
  unsigned char *raw = theme_property(x->display, RootWindow(x->display, 0), XA_RESOURCE_MANAGER, XA_STRING, &len);
  XrmInitialize();
  XrmDatabase db = raw ? XrmGetStringDatabase((char *)raw) : NULL;
  XFree(raw);
  if (!db) {
    const char *home = getenv("HOME");
    const char *files[] = {".Xdefaults", ".Xresources"};
    for (size_t i = 0; home && !db && i < sizeof files / sizeof *files; i++) {
      char path[4096];
      if (snprintf(path, sizeof path, "%s/%s", home, files[i]) >= (int)sizeof path)
        continue;
      FILE *file = imtools_config_open(path);
      if (!file)
        continue;
      struct stat st;
      if (!fstat(fileno(file), &st) && st.st_size > 0 && st.st_size <= 1024 * 1024) {
        size_t n = (size_t)st.st_size;
        char *text = malloc(n + 1);
        if (text && fread(text, 1, n, file) == n) {
          text[n] = 0;
          db = XrmGetStringDatabase(text);
        }
        free(text);
      }
      fclose(file);
    }
  }
  unsigned char *screen = theme_property(x->display, x->root, x->screen_resources, XA_STRING, &len);
  if (screen) {
    XrmDatabase local = XrmGetStringDatabase((const char *)screen);
    if (local)
      XrmCombineDatabase(local, &db, True);
    XFree(screen);
  }
  if (!db)
    return;
  XrmValue font;
  char *font_type;
  if (XrmGetResource(db, "im.faceName", "Im.FaceName", &font_type, &font) && font.size && font.size < sizeof x->font) {
    memcpy(x->font, font.addr, font.size);
    x->font[font.size] = 0;
  }
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    XrmValue value;
    char *type;
    int found = XrmGetResource(db, names[i].key, names[i].class, &type, &value);
    if (!found && !x->owner && !(colors->set & (1u << names[i].role))) {
      char key[80], class[80];
      snprintf(key, sizeof key, "xterm.%s", strchr(names[i].key, '.') + 1);
      snprintf(class, sizeof class, "XTerm.%s", strchr(names[i].class, '.') + 1);
      found = XrmGetResource(db, key, class, &type, &value);
    }
    if (found && value.size && value.size <= 256) {
      char name[257] = {0};
      memcpy(name, value.addr, value.size);
      xcolor_set(colors, x->display, names[i].role, name);
    }
  }
  XrmDestroyDatabase(db);
}

static uint32_t xsetting_uint(const uint8_t *p, int bytes, int little) {
  uint32_t value = 0;
  for (int i = 0; i < bytes; i++)
    value = (value << 8) | p[little ? bytes - i - 1 : i];
  return value;
}

static void gtk_color_list(XTheme *x, XThemeColors *colors, char *text) {
  static const struct {
    const char *name;
    int role;
  } roles[] = {{"bg_color", XT_BG},
               {"fg_color", XT_FG},
               {"selected_bg_color", XT_SELECTED},
               {"selected_fg_color", XT_SELECTED_TEXT},
               {"theme_bg_color", XT_BG},
               {"theme_fg_color", XT_FG},
               {"theme_selected_bg_color", XT_SELECTED},
               {"theme_selected_fg_color", XT_SELECTED_TEXT}};
  char *state;
  for (char *part = strtok_r(text, ";\n", &state); part; part = strtok_r(NULL, ";\n", &state)) {
    char key[64], value[128];
    if (sscanf(part, " %63[^:]: %127s", key, value) == 2)
      for (size_t i = 0; i < sizeof roles / sizeof *roles; i++)
        if (!strcmp(key, roles[i].name))
          xcolor_set(colors, x->display, roles[i].role, value);
  }
}

static void xsettings(XTheme *x, XThemeColors *colors, uint8_t *p, size_t size) {
  if (size < 12 || p[0] > 1)
    return;
  int little = p[0] == LSBFirst;
  unsigned count = xsetting_uint(p + 8, 4, little);
  const uint8_t *end = p + size;
  p += 12;
  for (unsigned i = 0; i < count && end - p >= 4; i++) {
    int kind = p[0];
    size_t len = xsetting_uint(p + 2, 2, little), padded = (len + 3) & ~(size_t)3;
    if ((size_t)(end - p) < padded + 8)
      return;
    const uint8_t *name = p + 4;
    p += padded + 8;
    if (kind == 1) {
      if (end - p < 4)
        return;
      size_t n = xsetting_uint(p, 4, little);
      p += 4;
      if (n > (size_t)(end - p))
        return;
      size_t skip = (n + 3) & ~(size_t)3;
      if (skip > (size_t)(end - p))
        return;
      if (len == 13 && !memcmp(name, "Net/ThemeName", len) && n < sizeof x->name) {
        memcpy(x->name, p, n);
        x->name[n] = 0;
      } else if (len == 12 && !memcmp(name, "Gtk/FontName", len) && n < sizeof x->font) {
        memcpy(x->font, p, n);
        x->font[n] = 0;
      } else if (len == 15 && !memcmp(name, "Gtk/ColorScheme", len) && n && n < 4096) {
        char scheme[4096];
        memcpy(scheme, p, n);
        scheme[n] = 0;
        gtk_color_list(x, colors, scheme);
      }
      p += skip;
    } else {
      int bytes = kind == 0 ? 4 : kind == 2 ? 8 : 0;
      if (!bytes || end - p < bytes)
        return;
      if (kind == 0 && len == 20 && !memcmp(name, "Gtk/EnableAnimations", len))
        x->reduced_motion = xsetting_uint(p, 4, little) == 0;
      p += bytes;
    }
  }
}

static void x_theme_read(XTheme *x);

static uint64_t x_theme_files(XTheme *x) {
  const char *home = getenv("HOME");
  const char *files[] = {".Xdefaults", ".Xresources", ".twmrc", ".twmrc."};
  uint64_t stamp = 0;
  for (size_t i = 0; home && i < sizeof files / sizeof *files; i++) {
    char path[4096];
    int n = i == 3 ? snprintf(path, sizeof path, "%s/%s%d", home, files[i], x->screen)
                   : snprintf(path, sizeof path, "%s/%s", home, files[i]);
    struct stat st;
    if (n >= 0 && n < (int)sizeof path && !stat(path, &st) && S_ISREG(st.st_mode)) {
#ifdef __APPLE__
      struct timespec time = st.st_mtimespec;
#else
      struct timespec time = st.st_mtim;
#endif
      stamp = stamp * 31 + st.st_ino + st.st_size + (uint64_t)time.tv_sec * 1000000000 + time.tv_nsec;
    }
  }
  return stamp;
}

static void x_theme_apply(void *ctx) {
  XTheme *x = ctx;
  uint64_t stamp = x_theme_files(x);
  if (stamp != x->files) {
    x->files = stamp;
    x_theme_read(x);
  }
  ViewTheme result;
  view_theme_linux_resolve(&result, x->has_base ? &x->base : NULL, x->name, x->font);
  result.reduced_motion |= x->reduced_motion;
  x->changed |= view_theme_publish(&result);
}

static void x_theme_read(XTheme *x) {
  Display *d = x->display;
  unsigned long len = 0;
  x->name[0] = x->font[0] = 0;
  x->reduced_motion = 0;
  XGrabServer(d);
  x->owner = XGetSelectionOwner(d, x->selection);
  if (x->owner)
    XSelectInput(d, x->owner, StructureNotifyMask | PropertyChangeMask);
  unsigned char *raw = theme_property(d, x->owner, x->settings, x->settings, &len);
  XUngrabServer(d);
  XFlush(d);
  XThemeColors c = {0};
  read_twm(x, &c);
  resource_colors(x, &c);
  if (raw) {
    xsettings(x, &c, raw, len);
    XFree(raw);
  }
  x->has_base = c.set != 0;
  if (!x->has_base)
    return;
  ViewTheme t = view_theme_base((c.set & (1u << XT_BG)) && view_theme_ink(c.rgb[XT_BG]) == 0xffffff);
  if (c.set & (1u << XT_BG)) {
    t.panel = c.rgb[XT_BG];
    t.canvas = view_theme_mix(t.panel, t.dark ? 0 : 0xffffff, 24);
    t.control = view_theme_mix(t.panel, t.dark ? 0xffffff : 0, 7);
    t.text = view_theme_ink(t.panel);
  }
  if (c.set & (1u << XT_FG))
    t.text = c.rgb[XT_FG];
  if (c.set & (1u << XT_BLUE))
    t.accent = t.blue = c.rgb[XT_BLUE];
  if (c.set & (1u << XT_ACCENT))
    t.accent = c.rgb[XT_ACCENT];
  t.selection = c.set & (1u << XT_SELECTED) ? c.rgb[XT_SELECTED] : t.accent;
  t.selection_text = c.set & (1u << XT_SELECTED_TEXT) ? c.rgb[XT_SELECTED_TEXT] : view_theme_ink(t.selection);
  t.border = c.set & (1u << XT_BORDER) ? c.rgb[XT_BORDER] : view_theme_mix(t.panel, t.text, 40);
  t.hover = view_theme_mix(t.control, t.text, 12);
  t.muted = view_theme_mix(t.panel, t.text, 72);
  if (c.set & (1u << XT_RED))
    t.red = c.rgb[XT_RED];
  if (c.set & (1u << XT_GREEN))
    t.green = c.rgb[XT_GREEN];
  if (c.set & (1u << XT_YELLOW))
    t.yellow = c.rgb[XT_YELLOW];
  if (c.set & (1u << XT_PURPLE))
    t.purple = c.rgb[XT_PURPLE];
  x->base = t;
}

static void x_theme_start(XTheme *x, Display *d, int screen) {
  char name[40];
  snprintf(name, sizeof name, "_XSETTINGS_S%d", screen);
  *x = (XTheme){.display = d,
                .screen = screen,
                .root = RootWindow(d, screen),
                .screen_resources = XInternAtom(d, "SCREEN_RESOURCES", False),
                .selection = XInternAtom(d, name, False),
                .manager = XInternAtom(d, "MANAGER", False),
                .settings = XInternAtom(d, "_XSETTINGS_SETTINGS", False)};
  XSelectInput(d, x->root, PropertyChangeMask | StructureNotifyMask);
  if (screen != 0)
    XSelectInput(d, RootWindow(d, 0), PropertyChangeMask);
  x->files = x_theme_files(x);
  x_theme_read(x);
  view_theme_bind(x_theme_apply, x);
}

static int x_theme_event(XTheme *x, const XEvent *event) {
  if ((event->type == PropertyNotify &&
       ((event->xproperty.window == RootWindow(x->display, 0) && event->xproperty.atom == XA_RESOURCE_MANAGER) ||
        (event->xproperty.window == x->root && event->xproperty.atom == x->screen_resources) ||
        (event->xproperty.window == x->owner && event->xproperty.atom == x->settings))) ||
      (event->type == DestroyNotify && event->xdestroywindow.window == x->owner) ||
      (event->type == ClientMessage && event->xclient.message_type == x->manager &&
       (Atom)event->xclient.data.l[1] == x->selection)) {
    x_theme_read(x);
    x_theme_apply(x);
  }
  return event->xany.window == x->root || event->xany.window == RootWindow(x->display, 0) ||
         (x->owner && event->xany.window == x->owner);
}
#endif
