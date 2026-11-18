#ifndef IM_VIEW_BRUSH_PICKER_H
#define IM_VIEW_BRUSH_PICKER_H

#include <stdint.h>

#if defined(HAVE_X11)
// Coordinates are device pixels relative to the X11 owner window.
int view_brush_picker_native_open(uintptr_t window, double x, double y);
int view_brush_picker_native_active(void);
// Pump the native menu and return its selected viewer key, or zero.
int view_brush_picker_native_poll(void);
void view_brush_picker_native_close(void);
#endif

#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
// Pass the X11 owner, or zero and an optional Wayland xdg_foreign handle.
int view_color_native_open(uintptr_t window, const char *wayland_parent);
int view_color_native_active(void);
// Pump the native chooser and return one when it applies or cancels.
int view_color_native_poll(void);
void view_color_native_close(void);
#endif

#endif
