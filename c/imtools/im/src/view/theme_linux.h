#ifndef IM_VIEW_THEME_LINUX_H
#define IM_VIEW_THEME_LINUX_H
#include "theme.h"
#include <poll.h>

enum { VIEW_THEME_POLL_MS = 1500 };
int view_theme_linux_tick(void);
int view_theme_wait(struct pollfd *fds, int count, int timeout);
void view_theme_wayland_refresh(void *context);
void view_theme_linux_resolve(ViewTheme *out, const ViewTheme *x11_base, const char *x11_theme, const char *x11_font);

#endif
