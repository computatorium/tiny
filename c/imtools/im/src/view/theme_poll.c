#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
#define _POSIX_C_SOURCE 200809L
#include "theme_linux.h"
#include "theme_portal.h"
#include <time.h>

void view_theme_wayland_refresh(void *context) {
  (void)context;
  ViewTheme theme;
  view_theme_linux_resolve(&theme, NULL, NULL, NULL);
  view_theme_publish(&theme);
}

int view_theme_linux_tick(void) {
  static int64_t next;
  static unsigned previous;
  struct timespec t;
  if (!clock_gettime(CLOCK_MONOTONIC, &t)) {
    int64_t now = (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
    int portal_changed = view_theme_portal_changed();
    if (portal_changed || now >= next) {
      if (portal_changed || next)
        view_theme_refresh();
      next = now + VIEW_THEME_POLL_MS;
    }
  }
  unsigned revision = view_theme_revision();
  int changed = revision != previous;
  previous = revision;
  return changed;
}
#endif
