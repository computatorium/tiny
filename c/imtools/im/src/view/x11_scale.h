#ifndef IM_VIEW_X11_SCALE_H
#define IM_VIEW_X11_SCALE_H
#include <X11/extensions/randr.h>
#include <dlfcn.h>
#include <time.h>

#if defined(__ELF__)
#pragma weak dlopen
#pragma weak dlsym
#pragma weak dlclose
#endif

// XRRMonitorInfo is part of the libXrandr ABI.
struct x11_monitor {
  Atom name;
  Bool primary, automatic;
  int outputs_count, x, y, width, height, mm_width, mm_height;
  XID *outputs;
};

struct x11_screen {
  int x, y, w, h;
  double scale;
};

struct x11_dpi {
  Display *display;
  Window root;
  Atom synthetic;
  int screen, count, events;
  double override;
  uint64_t next_check;
  void *library;
  struct x11_monitor *monitors;
  struct x11_monitor *(*get)(Display *, Window, Bool, int *);
  void (*release)(struct x11_monitor *);
  int (*update)(XEvent *);
};

static double x11_scale(double dpi) { return fmin(4, fmax(1, round(dpi / 24) / 4)); }

static void x11_dpi_resources(struct x11_dpi *dpi) {
  unsigned long len;
  unsigned char *raw = theme_property(dpi->display, dpi->root, XA_RESOURCE_MANAGER, XA_STRING, &len);
  XrmDatabase db = raw ? XrmGetStringDatabase((char *)raw) : NULL;
  XFree(raw);
  dpi->override = 0;
  if (!db)
    return;
  XrmValue value;
  char *type, *end;
  if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &value) && value.size) {
    double n = strtod(value.addr, &end);
    if (end != value.addr && isfinite(n) && n > 0)
      dpi->override = x11_scale(n);
  }
  XrmDestroyDatabase(db);
}

static int x11_dpi_monitors(struct x11_dpi *dpi) {
  if (dpi->events < 0)
    return 0;
  int count = 0;
  struct x11_monitor *monitors = dpi->get(dpi->display, dpi->root, False, &count);
  if (!monitors)
    count = 0;
  int changed = count != dpi->count;
  for (int i = 0; !changed && i < count; i++) {
    const struct x11_monitor *a = monitors + i, *b = dpi->monitors + i;
    changed =
        a->x != b->x || a->y != b->y || a->width != b->width || a->height != b->height || a->mm_width != b->mm_width;
  }
  if (dpi->monitors)
    dpi->release(dpi->monitors);
  dpi->count = count;
  dpi->monitors = monitors;
  return changed;
}

static int x11_dpi_tick(struct x11_dpi *dpi) {
  struct timespec time;
  if (dpi->events < 0 || clock_gettime(CLOCK_MONOTONIC, &time))
    return 0;
  uint64_t ms = (uint64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
  if (ms < dpi->next_check)
    return 0;
  dpi->next_check = ms + VIEW_THEME_POLL_MS;
  return x11_dpi_monitors(dpi);
}

static void x11_dpi_init(struct x11_dpi *dpi, Display *d, int screen) {
  *dpi = (struct x11_dpi){.display = d, .root = RootWindow(d, screen), .screen = screen, .events = -1};
  x11_dpi_resources(dpi);
#if defined(__ELF__)
  if (!dlopen || !dlsym || !dlclose)
    return;
#endif
  void *lib = dpi->library = dlopen("libXrandr.so.2", RTLD_LAZY | RTLD_LOCAL);
  if (!lib)
    return;
  Bool (*query)(Display *, int *, int *);
  Status (*version)(Display *, int *, int *);
  void (*select_events)(Display *, Window, int);
  _Static_assert(sizeof(void *) == sizeof(void (*)(void)), "dlsym pointer representation");
#define LOAD(dst, name) (memcpy(&(dst), &(void *){dlsym(lib, #name)}, sizeof(dst)), (dst) != NULL)
  if (!LOAD(query, XRRQueryExtension) || !LOAD(version, XRRQueryVersion) || !LOAD(select_events, XRRSelectInput) ||
      !LOAD(dpi->get, XRRGetMonitors) || !LOAD(dpi->release, XRRFreeMonitors) ||
      !LOAD(dpi->update, XRRUpdateConfiguration))
    return;
#undef LOAD
  int base, error, major, minor;
  if (!query(d, &base, &error) || !version(d, &major, &minor) || major < 1 || (major == 1 && minor < 5))
    return;
  dpi->synthetic = XInternAtom(d, "screen", False);
  dpi->events = base;
  select_events(d, dpi->root,
                RRScreenChangeNotifyMask | RRCrtcChangeNotifyMask | RROutputChangeNotifyMask |
                    RRResourceChangeNotifyMask);
  x11_dpi_tick(dpi);
}

static int x11_dpi_event(struct x11_dpi *dpi, XEvent *event) {
  if (event->type == PropertyNotify && event->xproperty.window == dpi->root &&
      event->xproperty.atom == XA_RESOURCE_MANAGER) {
    x11_dpi_resources(dpi);
    return 1;
  }
  if (dpi->events >= 0 &&
      (event->type == dpi->events + RRScreenChangeNotify || event->type == dpi->events + RRNotify)) {
    dpi->update(event);
    x11_dpi_monitors(dpi);
    return 1;
  }
  return 0;
}

static struct x11_screen x11_dpi_at(const struct x11_dpi *dpi, int x, int y) {
  Display *d = dpi->display;
  int w = DisplayWidth(d, dpi->screen), h = DisplayHeight(d, dpi->screen);
  int mm = DisplayWidthMM(d, dpi->screen);
  double base = mm > 0 ? w * 25.4 / mm : 96;
  const struct x11_monitor *best = NULL;
  for (int i = 0; dpi->monitors && i < dpi->count; i++) {
    const struct x11_monitor *m = dpi->monitors + i;
    if (x >= m->x && x - m->x < m->width && y >= m->y && y - m->y < m->height &&
        (!best || (int64_t)m->width * m->height < (int64_t)best->width * best->height))
      best = m;
  }
  if (!best)
    return (struct x11_screen){.w = w, .h = h, .scale = dpi->override ? dpi->override : x11_scale(base)};
  if (best->mm_width > 0 && !(best->automatic && dpi->count == 1 && best->name == dpi->synthetic))
    base = best->width * 25.4 / best->mm_width;
  return (struct x11_screen){best->x, best->y, best->width, best->height,
                             dpi->override ? dpi->override : x11_scale(base)};
}
#endif
