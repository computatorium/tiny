#define _POSIX_C_SOURCE 200809L
#include "brush_picker.h"
#include "menu.h"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef HAVE_XINPUT2
#include <X11/extensions/XInput2.h>
#endif
#include "theme_x11.h"
#include "x11_scale.h"

struct x11_frame {
  ViewBacking backing;
  uint32_t *pixels;
  size_t capacity;
  XImage *image;
};

struct x11_input {
  struct view_popup menu;
  struct view_color_picker color;
  int w, h, menu_scale, color_scale, pressed, source;
  uint32_t press_time;
  double scroll, menu_x, menu_y;
  Window command_window, popup;
  double command_x, command_y;
  int popup_scale;
  struct x11_frame popup_frame;
};

struct x11_paint {
  Display *display;
  const struct x11_dpi *dpi;
  Window root, owner, window;
  Atom close;
  int screen, w, h, target_w, target_h, dirty, pressed, source, xi_minor, mapped;
  double scale;
  struct x11_frame frame;
  struct {
    int active, moving, hint, source, device, x, y, offset_x, offset_y;
    double threshold;
  } grip;
};

static int x11_frame(Display *d, int screen, struct x11_frame *frame, int w, int h);
static void x11_frame_free(struct x11_frame *frame);
static void x11_present(Display *d, Window win, int s, struct x11_frame *frame, ViewRect area);
#ifdef HAVE_XINPUT2
static void xi_select(Display *d, Window win, int minor);
#endif

static void paint_position(const struct x11_paint *paint, Window window, int *x, int *y) {
  Window child;
  *x = 0, *y = 0;
  XTranslateCoordinates(paint->display, window, paint->root, 0, 0, x, y, &child);
}

static void paint_size_hints(struct x11_paint *paint, int x, int y) {
  XSizeHints size = {.flags = USPosition | PMinSize | PMaxSize | PWinGravity,
                     .x = x,
                     .y = y,
                     .min_width = paint->target_w,
                     .max_width = paint->target_w,
                     .min_height = paint->target_h,
                     .max_height = paint->target_h,
                     .win_gravity = StaticGravity};
  XSetWMNormalHints(paint->display, paint->window, &size);
}

static int paint_size(struct x11_paint *paint, struct x11_screen screen) {
  int w = (int)fmin(screen.w, round(760 * screen.scale));
  int h = view_paint_height(w, screen.scale);
  if (h < 1 || h > screen.h)
    return 0;
  if (paint->target_w == w && paint->target_h == h && paint->scale == screen.scale)
    return 0;
  paint->target_w = w;
  paint->target_h = h;
  paint->scale = screen.scale;
  return 1;
}

static void paint_reflow(struct x11_paint *paint, int x, int y) {
  if (paint_size(paint, x11_dpi_at(paint->dpi, x, y))) {
    paint_size_hints(paint, x, y);
    XResizeWindow(paint->display, paint->window, (unsigned)paint->target_w, (unsigned)paint->target_h);
    paint->dirty = 1;
  }
}

static int paint_open(struct x11_paint *paint, int x, int y, int anchored) {
  Display *d = paint->display;
  if (paint->window)
    return 0;
  struct x11_screen screen = x11_dpi_at(paint->dpi, x, y);
  paint->target_w = paint->target_h = 0;
  if (!paint_size(paint, screen))
    return 0;
  paint->w = paint->target_w, paint->h = paint->target_h;
  if (x11_frame(d, paint->screen, &paint->frame, paint->w, paint->h))
    return 0;
  if (anchored) {
    paint->grip.offset_x = (int)lround(10 * paint->scale);
    paint->grip.offset_y = paint->h / 2;
    x -= paint->grip.offset_x;
    y -= paint->grip.offset_y;
  } else
    y -= paint->h + 28;
  int max_x = screen.x + screen.w - paint->w, max_y = screen.y + screen.h - paint->h;
  x = x < screen.x ? screen.x : x > max_x ? max_x : x;
  y = y < screen.y ? screen.y : y > max_y ? max_y : y;
  Window win = XCreateSimpleWindow(d, paint->root, x, y, (unsigned)paint->w, (unsigned)paint->h, 0,
                                   view_theme()->border, view_theme()->panel);
  if (!win)
    return 0;
  XClassHint cls = {"im", "org.imtools.im"};
  XSetClassHint(d, win, &cls);
  XStoreName(d, win, "Paint");
  XSetTransientForHint(d, win, paint->owner);
  XSetWMProtocols(d, win, &paint->close, 1);
  paint->window = win;
  paint_size_hints(paint, x, y);
  Atom utility = XInternAtom(d, "_NET_WM_WINDOW_TYPE_UTILITY", False);
  XChangeProperty(d, win, XInternAtom(d, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace,
                  (unsigned char *)&utility, 1);
  long events = ExposureMask | StructureNotifyMask | FocusChangeMask | KeyPressMask | LeaveWindowMask;
#ifdef HAVE_XINPUT2
  if (paint->xi_minor >= 0)
    xi_select(d, win, paint->xi_minor);
  else
#endif
    events |= ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
  XSelectInput(d, win, events);
  XMapRaised(d, win);
  paint->mapped = 1;
  paint->dirty = 1;
  view_paint_set_detached(1);
  return 1;
}

static void paint_grip_end(struct x11_paint *paint, Time time) {
  if (!paint->grip.active)
    return;
#ifdef HAVE_XINPUT2
  if (paint->grip.device)
    XIUngrabDevice(paint->display, paint->grip.device, time);
  else
#endif
    XUngrabPointer(paint->display, time);
  paint->grip.active = paint->grip.moving = paint->grip.hint = 0;
  view_paint_drop_hint(0);
}

static void paint_dock(struct x11_paint *paint) {
  paint_grip_end(paint, CurrentTime);
  if (paint->window)
    XDestroyWindow(paint->display, paint->window);
  paint->window = None;
  paint->mapped = paint->pressed = paint->dirty = 0;
  view_paint_set_detached(0);
  x11_frame_free(&paint->frame);
}

static void paint_sync(struct x11_paint *paint) {
  if (!paint->window || paint->mapped == view_paint_visible())
    return;
  paint->mapped = view_paint_visible();
  if (paint->mapped) {
    XMapRaised(paint->display, paint->window);
    paint->dirty = 1;
  } else {
    paint_grip_end(paint, CurrentTime);
    paint->pressed = paint->dirty = 0;
    XUnmapWindow(paint->display, paint->window);
  }
}

static void paint_grip_start(struct x11_paint *paint, Window win, int source, int device, Time time, int x, int y) {
  int rc;
#ifdef HAVE_XINPUT2
  if (device) {
    unsigned char events[XIMaskLen(XI_Motion)] = {0};
    XISetMask(events, XI_ButtonRelease);
    XISetMask(events, XI_Motion);
    XIEventMask mask = {device, sizeof events, events};
    rc = XIGrabDevice(paint->display, device, win, time, None, GrabModeAsync, GrabModeAsync, False, &mask);
  } else
#endif
    rc = XGrabPointer(paint->display, win, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync,
                      None, None, time);
  if (rc != GrabSuccess && rc != AlreadyGrabbed)
    return;
  int left, top;
  paint_position(paint, win, &left, &top);
  paint->grip.active = 1;
  paint->grip.moving = 0;
  paint->grip.source = source;
  paint->grip.device = device;
  paint->grip.x = x;
  paint->grip.y = y;
  paint->grip.offset_x = x - left;
  paint->grip.offset_y = y - top;
  paint->grip.threshold = 4 * x11_dpi_at(paint->dpi, x, y).scale;
}

static int paint_grip_move(struct x11_paint *paint, Time time, int x, int y, int release) {
  int changed = 0;
  if (!paint->grip.moving &&
      (abs(x - paint->grip.x) >= paint->grip.threshold || abs(y - paint->grip.y) >= paint->grip.threshold)) {
    if (!paint->window) {
      if (!paint_open(paint, x, y, 1)) {
        if (release)
          paint_grip_end(paint, time);
        return 0;
      }
      changed = 1;
    }
    paint->grip.moving = 1;
  }
  int dock = 0;
  if (paint->grip.moving) {
    int left, top;
    paint_position(paint, paint->owner, &left, &top);
    dock = view_paint_dock_target(x - left, y - top);
    int hint = dock && !release;
    if (hint != paint->grip.hint) {
      paint->grip.hint = hint;
      view_paint_drop_hint(hint);
      changed = 1;
    }
    if (!dock || !release) {
      int px = x - paint->grip.offset_x, py = y - paint->grip.offset_y;
      paint_reflow(paint, px, py);
      XMoveWindow(paint->display, paint->window, px, py);
    }
  }
  if (release) {
    int clicked = !paint->grip.moving;
    paint_grip_end(paint, time);
    if (dock || (clicked && paint->window)) {
      paint_dock(paint);
      changed = 1;
    } else if (clicked)
      changed |= paint_open(paint, x, y, 1);
  }
  return changed;
}

static void pointer_cancel(struct x11_input *input) {
  input->pressed = 0;
  view_pointer(VIEW_POINTER_CANCEL, 0, 0);
}

static void input_layout(struct x11_input *input, int w, int h, double scale) {
  int preferred = (int)lround(scale);
  int menu_scale = (int)fmax(1, fmin(preferred, fmin(w / 180, h / 72)));
  if (input->menu.open && !input->popup && (input->w != w || input->h != h || input->menu_scale != menu_scale))
    view_popup_resize(&input->menu, w / menu_scale, h / menu_scale, input->menu_x / menu_scale,
                      input->menu_y / menu_scale);
  input->w = w;
  input->h = h;
  input->menu_scale = menu_scale;
  input->color_scale = (int)fmax(1, fmin(preferred, fmin(w / VIEW_COLOR_PICKER_WIDTH, h / VIEW_COLOR_PICKER_HEIGHT)));
}

static void open_menu_page(struct x11_input *input, double x, double y, enum view_menu_page page) {
  pointer_cancel(input);
  view_color_dismiss(&input->color);
  input->scroll = 0;
  input->menu_x = x;
  input->menu_y = y;
  int scale = input->menu_scale;
  view_popup_open_page(&input->menu, input->w / scale, input->h / scale, x / scale, y / scale, page);
}

static void popup_close(struct x11_input *input, Display *d) {
  if (!input->popup)
    return;
  XUngrabPointer(d, CurrentTime);
  XUngrabKeyboard(d, CurrentTime);
  XDestroyWindow(d, input->popup);
  input->popup = None;
  x11_frame_free(&input->popup_frame);
}

static int open_floating_menu(struct x11_input *input, const struct x11_paint *paint, double x, double y,
                              enum view_menu_page page) {
  Display *d = paint->display;
  popup_close(input, d);
  int px, py;
  paint_position(paint, paint->window, &px, &py);
  px += (int)x;
  py += (int)y;
  struct x11_screen screen = x11_dpi_at(paint->dpi, px, py);
  int scale = (int)fmax(1, fmin(lround(screen.scale), fmin(screen.w / 180, screen.h / 72)));
  pointer_cancel(input);
  view_color_dismiss(&input->color);
  input->scroll = 0;
  view_popup_open_page(&input->menu, screen.w / scale, screen.h / scale, (px - screen.x) / (double)scale,
                       (py - screen.y) / (double)scale, page);
  const int w = input->menu.w * scale, h = input->menu.h * scale;
  if (!input->menu.open || w < 1 || h < 1)
    return 0;
  XSetWindowAttributes attrs = {.override_redirect = True,
                                .background_pixel = view_theme()->panel,
                                .event_mask = ExposureMask | PointerMotionMask | ButtonPressMask | ButtonReleaseMask |
                                              KeyPressMask};
  Window popup = XCreateWindow(d, paint->root, screen.x + input->menu.x * scale, screen.y + input->menu.y * scale,
                               (unsigned)w, (unsigned)h, 0, CopyFromParent, InputOutput, CopyFromParent,
                               CWOverrideRedirect | CWBackPixel | CWEventMask, &attrs);
  if (!popup)
    return 0;
  input->popup = popup;
  XMapRaised(d, popup);
  int grabbed = XGrabPointer(d, popup, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
                             GrabModeAsync, None, None, CurrentTime);
  if (grabbed != GrabSuccess ||
      XGrabKeyboard(d, popup, False, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess) {
    popup_close(input, d);
    return 0;
  }
  input->popup_scale = scale;
  input->menu.x = input->menu.y = 0;
  return 1;
}

static void open_shelf_menu(struct x11_input *input, const struct x11_paint *paint, enum view_menu_page page) {
  int floating = paint->window && input->command_window == paint->window;
  Window owner = floating ? paint->window : paint->owner;
  double x = input->command_x, y = input->command_y;
  ViewRect anchor;
  if (page == VIEW_MENU_ADD_SWATCH ? view_add_anchor(floating, &anchor) : view_brush_anchor(floating, x, y, &anchor)) {
    x = anchor.x;
    y = anchor.y + anchor.h;
  }
  input->menu.open = 0;
  view_color_dismiss(&input->color);
  view_color_native_close();
  XFlush(paint->display);
  if (page == VIEW_MENU_BRUSH_TYPE && view_brush_picker_native_open(owner, x, y))
    return;
  if (floating && open_floating_menu(input, paint, x, y, page))
    return;
  if (floating) {
    x = input->w / 2;
    y = input->h / 2;
  }
  open_menu_page(input, x, y, page);
}

static int pointer_motion(struct x11_input *input, int source, uint32_t time, double x, double y, double pressure) {
  if (input->menu.open) {
    int row = view_popup_at(&input->menu, x / input->menu_scale, y / input->menu_scale);
    int changed = row != input->menu.row;
    input->menu.row = row;
    return changed;
  }
  if (input->pressed) {
    if (input->source != source)
      return 0;
    view_pointer_sample(VIEW_POINTER_MOVE, x, y, (uint32_t)(time - input->press_time), pressure);
    return 1;
  }
  return !input->color.open && view_hover(x, y);
}

static int pointer_button(struct x11_input *input, int source, uint32_t time, unsigned button, int down, unsigned mods,
                          double x, double y, double pressure, int press_phase, int *command) {
  if (button == 3 && down) {
    open_menu_page(input, x, y, VIEW_MENU_TOOLS);
  } else if (input->menu.open) {
    if (button == 1)
      *command = view_popup_button(&input->menu, down, x / input->menu_scale, y / input->menu_scale);
    else if (down && (button == 4 || button == 5))
      view_popup_scroll(&input->menu, button == 4 ? -3 : 3);
  } else if (input->color.open) {
    if (button == 1 && down)
      view_color_click(&input->color, input->w, input->h, input->color_scale, x, y);
  } else if (button == 1 && down && !input->pressed) {
    input->pressed = 1;
    input->source = source;
    input->press_time = time;
    view_pointer_sample(mods & Mod1Mask ? VIEW_POINTER_PAN_DOWN : press_phase, x, y, 0, pressure);
  } else if (button == 1 && !down && input->pressed && input->source == source) {
    input->pressed = 0;
    *command = view_pointer_sample(VIEW_POINTER_UP, x, y, (uint32_t)(time - input->press_time), pressure);
  } else if (down && button >= 4 && button <= 7) {
    if (!view_controls_scroll(x, y, button == 4 || button == 6 ? -1 : 1)) {
      if (button <= 5)
        view_zoom(button == 4 ? 1.25 : 0.8, x, y);
      else
        view_drag(button == 6 ? 24 : -24, 0);
    }
  } else
    return 0;
  return 1;
}

static int x11_motion(struct x11_input *input, struct x11_paint *paint, Window win, int source, uint32_t time, double x,
                      double y, int root_x, int root_y, double pressure) {
  if (input->popup || view_color_native_active() || view_brush_picker_native_active())
    return 0;
  if (paint->grip.active)
    return paint->grip.source == source ? paint_grip_move(paint, time, root_x, root_y, 0) : 0;
  if (win != paint->window)
    return pointer_motion(input, source, time, x, y, pressure);
  if (paint->pressed && paint->source == source) {
    view_paint_pointer(VIEW_POINTER_MOVE, x, y);
    paint->dirty = 1;
    return 1;
  }
  paint->dirty |= view_paint_hover(x, y);
  return 0;
}

static int x11_button(struct x11_input *input, struct x11_paint *paint, Window win, int source, int device,
                      uint32_t time, unsigned button, int down, unsigned mods, double x, double y, int root_x,
                      int root_y, double pressure, int press_phase, int *command) {
  if (paint->grip.active)
    return button == 1 && !down && paint->grip.source == source ? paint_grip_move(paint, time, root_x, root_y, 1) : 0;
  if (input->popup || view_color_native_active() || view_brush_picker_native_active())
    return 0;
  input->command_window = win;
  input->command_x = x;
  input->command_y = y;
  int floating = win == paint->window;
  if (button == 3 && !input->color.open && view_paint_context(floating, x, y)) {
    if (!down && (!floating || !open_floating_menu(input, paint, x, y, VIEW_MENU_SWATCH)))
      open_menu_page(input, floating ? input->w / 2 : x, floating ? input->h / 2 : y, VIEW_MENU_SWATCH);
    return 1;
  }
  if (button == 1 && down && !input->pressed && !paint->pressed && !input->menu.open && !input->color.open &&
      (win == paint->window || !paint->window) && view_paint_grip(x, y)) {
    paint_grip_start(paint, win, source, device, time, root_x, root_y);
    return 1;
  }
  if (!floating) {
    int color = input->color.open;
    int changed = pointer_button(input, source, time, button, down, mods, x, y, pressure, press_phase, command);
    if (paint->window && color)
      paint->dirty |= changed;
    return changed;
  }
  if (input->menu.open || input->color.open) {
    if (!down)
      return 0;
    input->menu.open = 0;
    view_color_dismiss(&input->color);
    return 1;
  }
  if (button == 1 && down && !paint->pressed && !input->pressed) {
    paint->pressed = 1;
    paint->source = source;
    view_paint_pointer(VIEW_POINTER_DOWN, x, y);
  } else if (button == 1 && !down && paint->pressed && paint->source == source) {
    paint->pressed = 0;
    *command = view_paint_pointer(VIEW_POINTER_UP, x, y);
  } else if (down && button >= 4 && button <= 7) {
    if (!view_paint_scroll(x, y, button == 4 || button == 6 ? -1 : 1))
      return 0;
  } else
    return 0;
  paint->dirty = 1;
  return 1;
}

#ifdef HAVE_XINPUT2
struct scroll_axis {
  int number, known;
  double increment, last;
};

struct xi_device {
  int id, slave, touchpad, pressure_axis;
  double pressure_min, pressure_max, pressure;
  struct scroll_axis x, y;
};

struct xi_pointer {
  int opcode, minor;
  Atom tapping, synaptics, pressure_label;
  double pinch_scale, pinch_x, pinch_y;
  struct xi_device *devices;
  int count;
};

static void xi_pressure(struct xi_device *device, double value) {
  if (isfinite(value))
    device->pressure = (fmin(device->pressure_max, fmax(device->pressure_min, value)) - device->pressure_min) /
                       (device->pressure_max - device->pressure_min);
}

static void xi_scroll_baseline(struct xi_device *device, const XIDeviceInfo *info) {
  for (int j = 0; j < info->num_classes; j++) {
    XIAnyClassInfo *cls = info->classes[j];
    if (cls->type != XIValuatorClass)
      continue;
    XIValuatorClassInfo *valuator = (XIValuatorClassInfo *)cls;
    struct scroll_axis *axis = device->x.increment && device->x.number == valuator->number   ? &device->x
                               : device->y.increment && device->y.number == valuator->number ? &device->y
                                                                                             : NULL;
    if (axis) {
      axis->known = 1;
      axis->last = valuator->value;
    }
  }
}

static void xi_devices(Display *d, struct xi_pointer *xi) {
  int count = 0;
  XIDeviceInfo *info = XIQueryDevice(d, XIAllDevices, &count);
  struct xi_device *devices = count ? calloc((size_t)count, sizeof *devices) : NULL;
  if (devices) {
    for (int i = 0; i < count; i++) {
      struct xi_device *device = &devices[i];
      if (!info[i].enabled || (info[i].use != XISlavePointer && info[i].use != XIMasterPointer))
        continue;
      device->id = info[i].deviceid;
      device->slave = info[i].use == XISlavePointer;
      device->pressure_axis = -1;
      device->pressure = -1;
      int touch = 0;
      for (int j = 0; j < info[i].num_classes; j++) {
        XIAnyClassInfo *cls = info[i].classes[j];
        if (cls->type == XITouchClass) {
          touch = 1;
          device->touchpad = ((XITouchClassInfo *)cls)->mode == XIDependentTouch;
        }
        if (cls->type == XIValuatorClass && info[i].use == XISlavePointer && cls->sourceid == device->id) {
          XIValuatorClassInfo *axis = (XIValuatorClassInfo *)cls;
          if (axis->label == xi->pressure_label && axis->mode == XIModeAbsolute && isfinite(axis->min) &&
              isfinite(axis->max) && axis->max > axis->min) {
            device->pressure_axis = axis->number;
            device->pressure_min = axis->min;
            device->pressure_max = axis->max;
            xi_pressure(device, axis->value);
          }
        }
        if (cls->type != XIScrollClass)
          continue;
        XIScrollClassInfo *scroll = (XIScrollClassInfo *)cls;
        struct scroll_axis *axis = scroll->scroll_type == XIScrollTypeHorizontal ? &device->x : &device->y;
        if (!axis->increment || (scroll->flags & XIScrollFlagPreferred)) {
          axis->number = scroll->number;
          axis->increment = scroll->increment;
        }
      }
      xi_scroll_baseline(device, &info[i]);
      if (info[i].use == XISlavePointer && (device->x.increment || device->y.increment || device->pressure_axis >= 0)) {
        int n = 0;
        Atom *props = XIListProperties(d, device->id, &n);
        for (int j = 0; j < n; j++)
          if (props[j] == xi->tapping || props[j] == xi->synaptics)
            device->touchpad = 1;
        if (props)
          XFree(props);
      }
      if (touch && !device->touchpad)
        device->pressure_axis = -1, device->pressure = -1;
    }
  }
  if (info)
    XIFreeDeviceInfo(info);
  free(xi->devices);
  xi->devices = devices;
  xi->count = devices ? count : 0;
}

static struct xi_device *xi_device(struct xi_pointer *xi, int sourceid) {
  for (int i = 0; i < xi->count; i++)
    if (xi->devices[i].id == sourceid)
      return &xi->devices[i];
  return NULL;
}

static void xi_select(Display *d, Window win, int minor) {
  unsigned char events[XIMaskLen(XI_LASTEVENT)] = {0}, buttons[XIMaskLen(XI_ButtonRelease)] = {0};
  XISetMask(events, XI_ButtonPress);
  XISetMask(events, XI_ButtonRelease);
  XISetMask(events, XI_Motion);
  XISetMask(events, XI_Enter);
  if (minor >= 4) {
    XISetMask(events, XI_GesturePinchBegin);
    XISetMask(events, XI_GesturePinchUpdate);
    XISetMask(events, XI_GesturePinchEnd);
  }
  // Select presses from physical devices so the implicit grab delivers their releases outside the window.
  XISetMask(buttons, XI_ButtonPress);
  XISetMask(buttons, XI_ButtonRelease);
  XIEventMask pointer[] = {{XIAllMasterDevices, sizeof events, events}, {XIAllDevices, sizeof buttons, buttons}};
  XISelectEvents(d, win, pointer, sizeof pointer / sizeof *pointer);
}

static int xi_init(Display *d, Window win, struct xi_pointer *xi) {
  int event_base, error_base, major = 2, minor = 4;
  if (!XQueryExtension(d, "XInputExtension", &xi->opcode, &event_base, &error_base) ||
      XIQueryVersion(d, &major, &minor) != Success || major < 2)
    return 0;
  xi->minor = major > 2 ? 4 : minor;
  xi_select(d, win, xi->minor);
  unsigned char changes[XIMaskLen(XI_HierarchyChanged)] = {0};
  XISetMask(changes, XI_HierarchyChanged);
  XISetMask(changes, XI_DeviceChanged);
  XIEventMask hierarchy = {XIAllDevices, sizeof changes, changes};
  XISelectEvents(d, DefaultRootWindow(d), &hierarchy, 1);
  xi->tapping = XInternAtom(d, "libinput Tapping Enabled", False);
  xi->synaptics = XInternAtom(d, "Synaptics Off", False);
  xi->pressure_label = XInternAtom(d, "Abs Pressure", False);
  xi_devices(d, xi);
  return 1;
}

static double xi_scroll(struct scroll_axis *axis, int number, double value) {
  if (!axis->increment || axis->number != number)
    return 0;
  double delta = axis->known ? (value - axis->last) / axis->increment : 0;
  axis->known = 1, axis->last = value;
  return delta;
}

static void xi_valuators(struct xi_device *device, const XIValuatorState *axes, double *x, double *y) {
  // XI2 packs a value for each set bit and omits axes that did not change.
  const double *value = axes->values;
  for (int i = 0; i < axes->mask_len * 8; i++)
    if (XIMaskIsSet(axes->mask, i)) {
      if (i == device->pressure_axis)
        xi_pressure(device, *value);
      if (x) {
        *x += xi_scroll(&device->x, i, *value);
        *y += xi_scroll(&device->y, i, *value);
      }
      value++;
    }
}

static int xi_event(Display *d, struct xi_pointer *xi, struct x11_input *input, struct x11_paint *paint,
                    const XGenericEventCookie *cookie, int *command) {
  switch (cookie->evtype) {
  case XI_DeviceChanged:
    if (((const XIDeviceChangedEvent *)cookie->data)->reason == XISlaveSwitch)
      return 0;
    xi_devices(d, xi);
    return 0;
  case XI_HierarchyChanged: {
    const XIHierarchyEvent *e = cookie->data;
    xi_devices(d, xi);
    int changed = 0;
    for (int i = 0; i < e->num_info; i++) {
      const XIHierarchyInfo *info = e->info + i;
      if (!(info->flags & (XIMasterRemoved | XISlaveRemoved | XISlaveDetached | XIDeviceDisabled)))
        continue;
      if (input->pressed && info->deviceid == input->source) {
        pointer_cancel(input);
        changed = 1;
      }
      if (paint->grip.active && info->deviceid == paint->grip.source) {
        paint_grip_end(paint, e->time);
        changed = 1;
      }
      if (paint->pressed && info->deviceid == paint->source) {
        paint->pressed = 0;
        view_paint_pointer(VIEW_POINTER_CANCEL, -1, -1);
        paint->dirty = 1;
      }
    }
    return changed;
  }
  case XI_Enter: {
    const XIEnterEvent *e = cookie->data;
    if (e->mode != XINotifyNormal)
      return 0;
    int count = 0;
    XIDeviceInfo *info = XIQueryDevice(d, XIAllDevices, &count);
    for (int i = 0; i < count; i++) {
      struct xi_device *device = xi_device(xi, info[i].deviceid);
      if (device)
        xi_scroll_baseline(device, &info[i]);
    }
    if (info)
      XIFreeDeviceInfo(info);
    return 0;
  }
  case XI_Motion: {
    const XIDeviceEvent *e = cookie->data;
    if (input->popup || view_color_native_active() || view_brush_picker_native_active() ||
        (e->event != paint->owner && e->event != paint->window))
      return 0;
    struct xi_device *device = xi_device(xi, e->sourceid);
    double x = 0, y = 0;
    if (device && device->touchpad)
      device->pressure = -1;
    if (device)
      xi_valuators(device, &e->valuators, &x, &y);
    int gripping = paint->grip.active;
    int changed = x11_motion(input, paint, e->event, e->sourceid, e->time, e->event_x, e->event_y, (int)e->root_x,
                             (int)e->root_y, device ? device->pressure : -1);
    if (!device || gripping || (e->flags & XIPointerEmulated))
      return changed;
    if (e->event == paint->window) {
      if ((x || y) && view_paint_scroll(e->event_x, e->event_y, x ? x : y))
        paint->dirty = changed = 1;
      return changed;
    }
    if (input->menu.open) {
      input->scroll += y * 3;
      int rows = (int)input->scroll;
      if (rows) {
        view_popup_scroll(&input->menu, rows);
        input->scroll -= rows;
      }
      return changed || rows;
    }
    if (input->color.open)
      return changed;
    if ((x || y) && view_controls_scroll(e->event_x, e->event_y, x ? x : y))
      return 1;
    if (device->touchpad) {
      if (x || y)
        view_drag(-24 * x, -24 * y);
    } else {
      if (x)
        view_drag(-24 * x, 0);
      if (y)
        view_zoom(pow(1.25, -y), e->event_x, e->event_y);
    }
    return changed || x || y;
  }
  case XI_ButtonPress:
  case XI_ButtonRelease: {
    const XIDeviceEvent *e = cookie->data;
    if (e->event != paint->owner && e->event != paint->window)
      return 0;
    int down = cookie->evtype == XI_ButtonPress;
    struct xi_device *device = xi_device(xi, e->sourceid);
    // The master sends a release after all physical devices release the button. Finish when the stroke's device
    // releases it.
    int owner = (input->pressed && input->source == e->sourceid) || (paint->pressed && paint->source == e->sourceid) ||
                (paint->grip.active && paint->grip.source == e->sourceid);
    if (device && device->slave && e->deviceid == e->sourceid && (down || e->detail != 1 || !owner))
      return 0;
    if (device && (e->flags & XIPointerEmulated) &&
        (((e->detail == 4 || e->detail == 5) && device->y.increment) ||
         ((e->detail == 6 || e->detail == 7) && device->x.increment)))
      return 0;
    int pad = device && device->touchpad && device->pressure_axis >= 0;
    if (pad && down && e->detail == 1)
      device->pressure = -1;
    if (device && device->pressure_axis >= 0)
      xi_valuators(device, &e->valuators, NULL, NULL);
    return x11_button(input, paint, e->event, e->sourceid, e->deviceid, e->time, (unsigned)e->detail, down,
                      e->mods.effective, e->event_x, e->event_y, (int)e->root_x, (int)e->root_y,
                      device ? device->pressure : -1, pad ? VIEW_POINTER_PRESSURE_DOWN : VIEW_POINTER_DOWN, command);
  }
  case XI_GesturePinchBegin: {
    const XIGesturePinchEvent *e = cookie->data;
    if (e->event != paint->owner || input->popup || input->menu.open || input->color.open ||
        view_color_native_active() || view_brush_picker_native_active())
      return 0;
    xi->pinch_x = e->event_x, xi->pinch_y = e->event_y;
    xi->pinch_scale = !view_controls_over(e->event_x, e->event_y);
    return 0;
  }
  case XI_GesturePinchUpdate: {
    const XIGesturePinchEvent *e = cookie->data;
    if (e->event != paint->owner || !xi->pinch_scale || input->pressed || input->menu.open || input->color.open ||
        paint->grip.active)
      return 0;
    view_drag(e->delta_x, e->delta_y);
    xi->pinch_x += e->delta_x, xi->pinch_y += e->delta_y;
    if (e->scale > 0)
      view_zoom(e->scale / xi->pinch_scale, xi->pinch_x, xi->pinch_y), xi->pinch_scale = e->scale;
    return 1;
  }
  case XI_GesturePinchEnd:
    xi->pinch_scale = 0;
  }
  return 0;
}
#endif

static int x11_layout_ok(const XImage *xi, int w) {
  const uint32_t endian = 1;
  int order = *(const uint8_t *)&endian ? LSBFirst : MSBFirst;
  return xi && w > 0 && xi->bits_per_pixel == 32 && xi->byte_order == order && xi->bytes_per_line > 0 &&
         (size_t)xi->bytes_per_line == (size_t)w * 4;
}

static int x11_frame(Display *d, int screen, struct x11_frame *frame, int w, int h) {
  if (view_framebuffer(&frame->pixels, &frame->capacity, w, h))
    return -1;
  if (frame->image && frame->image->width == w && frame->image->height == h)
    return 0;
  if (frame->image)
    XDestroyImage(frame->image);
  frame->image = XCreateImage(d, DefaultVisual(d, screen), (unsigned)DefaultDepth(d, screen), ZPixmap, 0, NULL,
                              (unsigned)w, (unsigned)h, 32, 0);
  if (x11_layout_ok(frame->image, w))
    return 0;
  if (frame->image)
    XDestroyImage(frame->image);
  frame->image = NULL;
  return -1;
}

static void x11_frame_free(struct x11_frame *frame) {
  if (frame->image)
    XDestroyImage(frame->image);
  view_backing_close(&frame->backing);
  free(frame->pixels);
  *frame = (struct x11_frame){0};
}

static void x11_present(Display *d, Window win, int screen, struct x11_frame *frame, ViewRect region) {
  if (region.x + region.w > frame->image->width)
    region.w = frame->image->width - region.x;
  if (region.y + region.h > frame->image->height)
    region.h = frame->image->height - region.y;
  if (region.w <= 0 || region.h <= 0)
    return;
  frame->image->data = (char *)frame->pixels;
  XPutImage(d, win, DefaultGC(d, screen), frame->image, region.x, region.y, region.x, region.y, (unsigned)region.w,
            (unsigned)region.h);
  frame->image->data = NULL;
}

static int owner_scale(const struct x11_paint *paint, int w, int h, double *scale) {
  int x, y;
  paint_position(paint, paint->owner, &x, &y);
  double next = x11_dpi_at(paint->dpi, x + w / 2, y + h / 2).scale;
  if (*scale == next)
    return 0;
  *scale = next;
  view_ui_scale(next);
  return 1;
}

static int dpi_layout(struct x11_paint *paint, struct x11_input *input, int w, int h, double *scale) {
  if (paint->window) {
    int x, y;
    paint_position(paint, paint->window, &x, &y);
    paint_reflow(paint, x, y);
  }
  if (!owner_scale(paint, w, h, scale))
    return 0;
  input_layout(input, w, h, *scale);
  return 1;
}

static void x11_icon(Display *d, Window win) {
  enum { edge = VIEW_ICON_EDGE };
  uint8_t *rgba = view_icon_rgba();
  if (!rgba)
    return;
  Atom property = XInternAtom(d, "_NET_WM_ICON", False);
  // Xlib reads an array of longs for format 32 and sends the low 32 bits of each.
  unsigned long chunk[1024] = {edge, edge};
  int n = 2, mode = PropModeReplace;
  for (int i = 0; i < edge * edge * 4; i += 4) {
    chunk[n++] =
        (unsigned long)rgba[i + 3] << 24 | (unsigned long)rgba[i] << 16 | (unsigned long)rgba[i + 1] << 8 | rgba[i + 2];
    if (n == (int)(sizeof chunk / sizeof *chunk)) {
      XChangeProperty(d, win, property, XA_CARDINAL, 32, mode, (const unsigned char *)chunk, n);
      n = 0;
      mode = PropModeAppend;
    }
  }
  if (n)
    XChangeProperty(d, win, property, XA_CARDINAL, 32, mode, (const unsigned char *)chunk, n);
  free(rgba);
}

static void x11_copy_image(void) {
  uint8_t *data = NULL;
  size_t size = 0;
  int copied = !view_copy_png(&data, &size) && view_clipboard_owner_start(data, size, "x11");
  free(data);
  view_copy_status(copied);
}

static void x11_fullscreen(Display *d, Window win, int screen) {
  Atom state = XInternAtom(d, "_NET_WM_STATE", False);
  Atom fullscreen = XInternAtom(d, "_NET_WM_STATE_FULLSCREEN", False);
  XEvent e = {.xclient = {.type = ClientMessage,
                          .window = win,
                          .message_type = state,
                          .format = 32,
                          .data.l = {2, (long)fullscreen, 0, 1, 0}}};
  XSendEvent(d, RootWindow(d, screen), False, SubstructureNotifyMask | SubstructureRedirectMask, &e);
}

int view_x11(void) {
  Display *d = XOpenDisplay(NULL);
  if (!d)
    return -1;
  int s = DefaultScreen(d), iw, ih;
  Visual *vis = DefaultVisual(d, s);
  if (DefaultDepth(d, s) != 24 || vis->class != TrueColor || vis->red_mask != 0xff0000 || vis->green_mask != 0xff00 ||
      vis->blue_mask != 0xff) {
    XCloseDisplay(d);
    return -1;
  }
  XTheme theme;
  x_theme_start(&theme, d, s);
  struct x11_dpi dpi;
  x11_dpi_init(&dpi, d, s);
  Window root = RootWindow(d, s), pointer_root, pointer_child;
  int root_x, root_y, pointer_x, pointer_y;
  unsigned pointer_mask;
  if (!XQueryPointer(d, root, &pointer_root, &pointer_child, &root_x, &root_y, &pointer_x, &pointer_y, &pointer_mask))
    root_x = root_y = 0;
  struct x11_screen screen = x11_dpi_at(&dpi, root_x, root_y);
  double scale = screen.scale;
  view_ui_scale(scale);
  view_image_size(&iw, &ih);
  double available_w = screen.w * .9, available_h = screen.h * .9;
  double sc = fmin(1, fmin(available_w / iw, available_h / ih));
  int w = (int)fmax(1, fmin(available_w, fmax(iw * sc, 320 * scale)));
  int shelf_height = view_paint_height(w, scale);
  double min_h = fmax(200 * scale, shelf_height + 64 * scale);
  int h = (int)fmax(1, fmin(available_h, fmax(ih * sc, min_h))), dirty = 1;
  Window win = XCreateSimpleWindow(d, root, screen.x, screen.y, (unsigned)w, (unsigned)h, 0, 0, view_theme()->canvas);
  Atom del = XInternAtom(d, "WM_DELETE_WINDOW", False);
  Atom protocols = XInternAtom(d, "WM_PROTOCOLS", False);
  Atom net_name = XInternAtom(d, "_NET_WM_NAME", False);
  Atom utf8 = XInternAtom(d, "UTF8_STRING", False);
  XClassHint cls = {"im", "org.imtools.im"};
  XSetClassHint(d, win, &cls);
  x11_icon(d, win);
  XSetWMProtocols(d, win, &del, 1);
  XSizeHints hints = {.flags = PMinSize, .min_width = VIEW_COLOR_PICKER_WIDTH, .min_height = VIEW_COLOR_PICKER_HEIGHT};
  XSetWMNormalHints(d, win, &hints);
  long events = ExposureMask | KeyPressMask | StructureNotifyMask | FocusChangeMask | LeaveWindowMask;
  struct x11_input gui = {0};
  input_layout(&gui, w, h, scale);
  struct x11_paint paint = {
      .display = d, .dpi = &dpi, .root = root, .owner = win, .close = del, .screen = s, .xi_minor = -1};
#ifdef HAVE_XINPUT2
  struct xi_pointer input = {0};
  int have_xi = xi_init(d, win, &input);
  if (have_xi)
    paint.xi_minor = input.minor;
  else
#endif
    events |= ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
  XSelectInput(d, win, events);
  XMapWindow(d, win);
  XSync(d, False);
  struct x11_frame frame = {0};
  ViewPresentation shown = {0};
  ViewRect exposed = {0};
  char last_title[1024] = "";
  int result = -1, batch = 0;
  view_resize(w, h);
  for (int run = 1; run;) {
    if (gui.popup && !gui.menu.open)
      popup_close(&gui, d);
    dirty |= view_work_changed();
    int picked = view_brush_picker_native_poll();
    int color_closed = view_color_native_poll();
    if (picked || color_closed) {
      if (picked)
        view_key(picked);
      dirty = 1;
      paint.dirty = paint.mapped;
    }
    paint_sync(&paint);
    if (x11_dpi_tick(&dpi))
      dirty |= dpi_layout(&paint, &gui, w, h, &scale);
    if (view_theme_linux_tick() || theme.changed) {
      theme.changed = 0;
      dirty = 1;
      paint.dirty = paint.mapped;
    }
    if ((dirty || paint.dirty) && (batch >= 128 || !XPending(d))) {
      if (dirty) {
        if (x11_frame(d, s, &frame, w, h)) {
          result = -1;
          break;
        }
        view_render_backing(&frame.backing, frame.pixels, w, h);
        if ((!gui.popup && gui.menu.open) || gui.color.open)
          frame.backing.scene = frame.backing.rendered.scene = 0;
        if (!gui.popup)
          view_popup_draw(&gui.menu, frame.pixels, w, h, gui.menu_scale);
        view_color_draw(&gui.color, frame.pixels, w, h, gui.color_scale);
        ViewRect damage[VIEW_DAMAGE_MAX];
        int regions = view_presentation_damage(&shown, &frame.backing.rendered, damage);
        for (int i = 0; i < regions; i++)
          x11_present(d, win, s, &frame, damage[i]);
        if (exposed.w && !(regions == 1 && damage[0].w == w && damage[0].h == h))
          x11_present(d, win, s, &frame, exposed);
        exposed = (ViewRect){0};
        shown = frame.backing.rendered;
        const char *title = view_title();
        if (strcmp(last_title, title)) {
          snprintf(last_title, sizeof last_title, "%s", title);
          XChangeProperty(d, win, net_name, utf8, 8, PropModeReplace, (const unsigned char *)title, (int)strlen(title));
          XStoreName(d, win, title);
        }
        if (result < 0) {
          XSync(d, False);
          view_ready();
        }
        result = 0;
        dirty = 0;
      }
      if (gui.popup) {
        int pw = gui.menu.w * gui.popup_scale, ph = gui.menu.h * gui.popup_scale;
        if (x11_frame(d, s, &gui.popup_frame, pw, ph)) {
          gui.menu.open = 0;
          popup_close(&gui, d);
        } else {
          view_popup_draw(&gui.menu, gui.popup_frame.pixels, pw, ph, gui.popup_scale);
          x11_present(d, gui.popup, s, &gui.popup_frame, (ViewRect){0, 0, pw, ph});
        }
      }
      if (paint.dirty && paint.mapped) {
        if (view_paint_height(paint.target_w, paint.scale) != paint.target_h) {
          int x, y;
          paint_position(&paint, paint.window, &x, &y);
          paint_reflow(&paint, x, y);
        }
        if (x11_frame(d, s, &paint.frame, paint.w, paint.h)) {
          paint_dock(&paint);
          dirty = 1;
          continue;
        }
        view_paint_render(paint.frame.pixels, paint.w, paint.h, paint.scale);
        x11_present(d, paint.window, s, &paint.frame, (ViewRect){0, 0, paint.w, paint.h});
        paint.dirty = 0;
      }
      if (!paint.mapped)
        paint.dirty = 0;
      XFlush(d);
    }
    if (batch >= 128 || (!dirty && !paint.dirty))
      batch = 0;
    if (!XPending(d)) {
      struct pollfd fd = {ConnectionNumber(d), POLLIN, 0};
      int native = view_color_native_active() || view_brush_picker_native_active();
      int timeout = native ? 16 : view_work_pending() ? VIEW_WORK_TICK_MS : VIEW_THEME_POLL_MS;
      int ready = view_theme_wait(&fd, 1, timeout);
      if (ready < 0 && errno != EINTR) {
        result = -1;
        break;
      }
      if (ready <= 0)
        continue;
    }
    XEvent e;
    XNextEvent(d, &e);
    batch++;
    if (x11_dpi_event(&dpi, &e))
      dirty |= dpi_layout(&paint, &gui, w, h, &scale);
    if (x_theme_event(&theme, &e))
      continue;
    int panel_event = paint.window && e.xany.window == paint.window;
    int popup_event = gui.popup && e.xany.window == gui.popup;
    int k = 0;
    switch (e.type) {
#ifdef HAVE_XINPUT2
    case GenericEvent:
      if (have_xi && e.xcookie.extension == input.opcode && XGetEventData(d, &e.xcookie)) {
        dirty |= xi_event(d, &input, &gui, &paint, &e.xcookie, &k);
        XFreeEventData(d, &e.xcookie);
      }
      break;
#endif
    case Expose:
      if (popup_event)
        dirty = 1;
      else if (panel_event)
        paint.dirty = 1;
      else if (e.xexpose.window == win) {
        exposed = view_rect_union(exposed, (ViewRect){e.xexpose.x, e.xexpose.y, e.xexpose.width, e.xexpose.height});
        dirty = 1;
      }
      break;
    case ConfigureNotify:
      if (e.xconfigure.window == paint.window) {
        if (paint.w != e.xconfigure.width || paint.h != e.xconfigure.height) {
          paint.w = e.xconfigure.width, paint.h = e.xconfigure.height;
          paint.dirty = 1;
        }
        if (!paint.grip.active) {
          int x, y;
          paint_position(&paint, paint.window, &x, &y);
          paint_reflow(&paint, x, y);
        }
      } else if (e.xconfigure.window == win) {
        int changed = owner_scale(&paint, e.xconfigure.width, e.xconfigure.height, &scale);
        if (changed || e.xconfigure.width != w || e.xconfigure.height != h) {
          w = e.xconfigure.width, h = e.xconfigure.height, dirty = 1;
          input_layout(&gui, w, h, scale);
          view_resize(w, h);
        }
      }
      break;
    case KeyPress: {
      if ((!panel_event && !popup_event && e.xkey.window != win) || view_color_native_active() ||
          view_brush_picker_native_active())
        break;
      gui.command_window = e.xkey.window;
      gui.command_x = 12 * gui.menu_scale;
      gui.command_y = 12 * gui.menu_scale;
      KeySym ks = XLookupKeysym(&e.xkey, 0);
      if (panel_event && ks == XK_Escape && !gui.menu.open && !gui.color.open && !view_color_sampling()) {
        k = K_PAINT_DOCK;
        break;
      }
      if (!panel_event && !popup_event && (ks == XK_Menu || (ks == XK_F10 && (e.xkey.state & ShiftMask)))) {
        open_menu_page(&gui, 12 * gui.menu_scale, 12 * gui.menu_scale, VIEW_MENU_TOOLS);
        view_popup_key(&gui.menu, K_HOME);
        dirty = 1;
        break;
      }
      char c = 0;
      XLookupString(&e.xkey, &c, 1, NULL, NULL);
      if (e.xkey.state & ControlMask) {
        if (ks == XK_c)
          k = K_COPY;
        else if (ks == XK_z)
          k = e.xkey.state & ShiftMask ? K_REDO : K_UNDO;
        else if (ks == XK_y)
          k = K_REDO;
        else if (ks == XK_s)
          k = 's';
      } else
        k = ks == XK_Left       ? K_LEFT
            : ks == XK_Right    ? K_RIGHT
            : ks == XK_Up       ? K_UP
            : ks == XK_Down     ? K_DOWN
            : ks == XK_Home     ? K_HOME
            : ks == XK_End      ? K_END
            : ks == XK_KP_Enter ? '\r'
                                : (unsigned char)c;
      if (gui.menu.open) {
        k = view_popup_key(&gui.menu, k);
        dirty = 1;
      } else if (gui.color.open) {
        view_color_key(&gui.color, k);
        k = 0;
        dirty = 1;
        paint.dirty = paint.window != None;
      }
      break;
    }
    case ButtonPress:
    case ButtonRelease:
      if (popup_event) {
        const int down = e.type == ButtonPress;
        if (e.xbutton.button == 1)
          k = view_popup_button(&gui.menu, down, (double)e.xbutton.x / gui.popup_scale,
                                (double)e.xbutton.y / gui.popup_scale);
        else if (down && (e.xbutton.button == 4 || e.xbutton.button == 5))
          view_popup_scroll(&gui.menu, e.xbutton.button == 4 ? -3 : 3);
        else if (down)
          gui.menu.open = 0;
        dirty = 1;
      } else if (panel_event || e.xbutton.window == win)
        dirty |= x11_button(&gui, &paint, e.xbutton.window, 0, 0, e.xbutton.time, e.xbutton.button,
                            e.type == ButtonPress, e.xbutton.state, e.xbutton.x, e.xbutton.y, e.xbutton.x_root,
                            e.xbutton.y_root, -1, VIEW_POINTER_DOWN, &k);
      break;
    case FocusOut:
      if (e.xfocus.mode != NotifyNormal || paint.grip.active)
        break;
      if ((gui.menu.open || gui.color.open) && (panel_event || e.xfocus.window == win)) {
        Window focused;
        int revert;
        XGetInputFocus(d, &focused, &revert);
        if (focused != win && (!paint.window || focused != paint.window)) {
          gui.menu.open = 0;
          view_color_dismiss(&gui.color);
          dirty = 1;
        }
      }
      if (panel_event) {
        paint.pressed = 0;
        view_paint_pointer(VIEW_POINTER_CANCEL, -1, -1);
        paint.dirty = 1;
        break;
      }
      if (e.xfocus.window != win)
        break;
#ifdef HAVE_XINPUT2
      input.pinch_scale = 0;
#endif
      pointer_cancel(&gui);
      dirty = 1;
      break;
    case LeaveNotify:
      if (panel_event)
        paint.dirty |= view_paint_hover(-1, -1);
      else if (e.xcrossing.window == win)
        dirty |= view_hover(-1, -1);
      break;
    case MotionNotify:
      if (popup_event) {
        int row =
            view_popup_at(&gui.menu, (double)e.xmotion.x / gui.popup_scale, (double)e.xmotion.y / gui.popup_scale);
        dirty |= gui.menu.row != row;
        gui.menu.row = row;
      } else if (panel_event || e.xmotion.window == win)
        dirty |= x11_motion(&gui, &paint, e.xmotion.window, 0, e.xmotion.time, e.xmotion.x, e.xmotion.y,
                            e.xmotion.x_root, e.xmotion.y_root, -1);
      break;
    case ClientMessage:
      if (e.xclient.message_type == protocols && e.xclient.format == 32 && (Atom)e.xclient.data.l[0] == del) {
        if (panel_event) {
          gui.menu.open = 0;
          view_color_dismiss(&gui.color);
          view_color_native_close();
          view_brush_picker_native_close();
          paint_dock(&paint);
          dirty = 1;
        } else if (e.xclient.window == win)
          run = 0;
      }
      break;
    case DestroyNotify:
      if (e.xdestroywindow.window == paint.window) {
        gui.menu.open = 0;
        view_color_dismiss(&gui.color);
        view_color_native_close();
        view_brush_picker_native_close();
        paint.window = None;
        paint_dock(&paint);
        dirty = 1;
      } else if (e.xdestroywindow.window == win) {
        win = None;
        run = 0;
      }
      break;
    }
    if (k) {
      int r = view_key(k);
      if (r < 0)
        run = 0;
      else if (r == VIEW_EXPORT)
        view_export_default();
      else if (r == VIEW_COPY)
        x11_copy_image();
      else if (r == VIEW_BRUSH_COLOR) {
        Window owner = gui.command_window == paint.window && paint.mapped ? paint.window : win;
        if (gui.pressed)
          pointer_cancel(&gui);
        gui.menu.open = 0;
        view_brush_picker_native_close();
        XFlush(d);
        if (!view_color_native_open(owner, NULL))
          view_color_open(&gui.color);
      } else if (r == VIEW_BRUSH_PICKER || r == VIEW_ADD_MENU) {
        if (gui.pressed)
          pointer_cancel(&gui);
        open_shelf_menu(&gui, &paint, r == VIEW_ADD_MENU ? VIEW_MENU_ADD_SWATCH : VIEW_MENU_BRUSH_TYPE);
      } else if (r == VIEW_FULLSCREEN)
        x11_fullscreen(d, win, s);
      else if (r == VIEW_PAINT_DOCK) {
        if (paint.window)
          paint_dock(&paint);
        else {
          int x, y;
          paint_position(&paint, win, &x, &y);
          paint_open(&paint, x + 18, y + h, 0);
        }
      }
      dirty |= r > 0;
      if (paint.window)
        paint.dirty |= r > 0;
    }
  }
  popup_close(&gui, d);
  view_brush_picker_native_close();
  view_color_native_close();
  view_color_dismiss(&gui.color);
  paint_dock(&paint);
  x11_frame_free(&frame);
#ifdef HAVE_XINPUT2
  free(input.devices);
#endif
  if (win)
    XDestroyWindow(d, win);
  view_theme_bind(NULL, NULL);
  if (dpi.monitors)
    dpi.release(dpi.monitors);
  XCloseDisplay(d);
  if (dpi.library)
    dlclose(dpi.library);
  return result;
}
