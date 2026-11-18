#define _POSIX_C_SOURCE 200809L
#include "menu.h"
#include "brush_picker.h"
#include "paint_font.h"
#include "theme_linux.h"
#include "../../../common/clipboard_process.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include "wayland_tablet.h"

static const struct wl_interface xdg_surface_if, xdg_toplevel_if, deco_if, popup_if, positioner_if;
static const struct wl_interface *positioner_args[] = {&positioner_if},
                                 *popup_args[] = {&popup_if, &xdg_surface_if, &positioner_if};
static const struct wl_interface *t_surface[] = {&xdg_surface_if, &wl_surface_interface}, *t_top[] = {&xdg_toplevel_if},
                                 *t_deco[] = {&deco_if, &xdg_toplevel_if}, *t_output[] = {&wl_output_interface};
static const struct wl_message wm_req[] = {{"destroy", "", NULL},
                                           {"create_positioner", "n", positioner_args},
                                           {"get_xdg_surface", "no", t_surface},
                                           {"pong", "u", NULL}},
                               wm_ev[] = {{"ping", "u", NULL}};
static const struct wl_interface wm_if = {"xdg_wm_base", 4, 4, wm_req, 1, wm_ev};
static const struct wl_message surf_req[] = {{"destroy", "", NULL},
                                             {"get_toplevel", "n", t_top},
                                             {"get_popup", "n?oo", popup_args},
                                             {"set_window_geometry", "iiii", NULL},
                                             {"ack_configure", "u", NULL}},
                               surf_ev[] = {{"configure", "u", NULL}};
static const struct wl_interface xdg_surface_if = {"xdg_surface", 4, 5, surf_req, 1, surf_ev};
static const struct wl_message
    top_req[] = {{"destroy", "", NULL},         {"set_parent", "?o", NULL},         {"set_title", "s", NULL},
                 {"set_app_id", "s", NULL},     {"show_window_menu", "ouii", NULL}, {"move", "ou", NULL},
                 {"resize", "ouu", NULL},       {"set_max_size", "ii", NULL},       {"set_min_size", "ii", NULL},
                 {"set_maximized", "", NULL},   {"unset_maximized", "", NULL},      {"set_fullscreen", "?o", t_output},
                 {"unset_fullscreen", "", NULL}},
    top_ev[] = {{"configure", "iia", NULL}, {"close", "", NULL}, {"configure_bounds", "4ii", NULL}};
static const struct wl_interface xdg_toplevel_if = {"xdg_toplevel", 4, sizeof top_req / sizeof *top_req,
                                                    top_req,        3, top_ev};
static const struct wl_message dm_req[] = {{"destroy", "", NULL}, {"get_toplevel_decoration", "no", t_deco}};
static const struct wl_interface dm_if = {"zxdg_decoration_manager_v1", 1, 2, dm_req, 0, NULL};
static const struct wl_message deco_req[] = {{"destroy", "", NULL}, {"set_mode", "u", NULL}},
                               deco_ev[] = {{"configure", "u", NULL}};
static const struct wl_interface deco_if = {"zxdg_toplevel_decoration_v1", 1, 2, deco_req, 1, deco_ev};
static const struct wl_interface pinch_if;
static const struct wl_interface *pinch_args[] = {&pinch_if, &wl_pointer_interface},
                                 *pinch_begin_args[] = {NULL, NULL, &wl_surface_interface, NULL};
static const struct wl_message gestures_req[] = {{"get_swipe_gesture", "no", NULL},
                                                 {"get_pinch_gesture", "no", pinch_args}};
static const struct wl_interface gestures_if = {"zwp_pointer_gestures_v1", 1, 2, gestures_req, 0, NULL};
static const struct wl_message pinch_req[] = {{"destroy", "", NULL}}, pinch_ev[] = {{"begin", "uuou", pinch_begin_args},
                                                                                    {"update", "uffff", NULL},
                                                                                    {"end", "uui", NULL}};
static const struct wl_interface pinch_if = {"zwp_pointer_gesture_pinch_v1", 1, 1, pinch_req, 3, pinch_ev};
static const struct wl_interface icon_if;
static const struct wl_interface *icon_create_args[] = {&icon_if}, *icon_set_args[] = {&xdg_toplevel_if, &icon_if},
                                 *icon_buffer_args[] = {&wl_buffer_interface, NULL};
static const struct wl_message icon_mgr_req[] = {{"destroy", "", NULL},
                                                 {"create_icon", "n", icon_create_args},
                                                 {"set_icon", "o?o", icon_set_args}},
                               icon_mgr_ev[] = {{"icon_size", "i", NULL}, {"done", "", NULL}};
static const struct wl_interface icon_mgr_if = {"xdg_toplevel_icon_manager_v1", 1, 3, icon_mgr_req, 2, icon_mgr_ev};
static const struct wl_message icon_req[] = {
    {"destroy", "", NULL}, {"set_name", "s", NULL}, {"add_buffer", "oi", icon_buffer_args}};
static const struct wl_interface icon_if = {"xdg_toplevel_icon_v1", 1, 3, icon_req, 0, NULL};
static const struct wl_message exported_req[] = {{"destroy", "", NULL}};
static const struct wl_message exported_ev[] = {{"handle", "s", NULL}};
static const struct wl_interface exported_if = {"zxdg_exported_v2", 1, 1, exported_req, 1, exported_ev};
static const struct wl_interface *export_args[] = {&exported_if, &wl_surface_interface};
static const struct wl_message exporter_req[] = {{"destroy", "", NULL}, {"export_toplevel", "no", export_args}};
static const struct wl_interface exporter_if = {"zxdg_exporter_v2", 1, 2, exporter_req, 0, NULL};
static struct wl_proxy *exporter, *color_parent;
static const char app_id[] = "org.imtools.im";

static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_surface *surf;
static struct wl_proxy *wm, *dm, *deco, *xsurf, *top, *gestures, *pinch;
static struct wl_proxy *icon_manager, *tablet_manager, *tablet_seat;
static uint32_t seat_name_id, tablet_manager_id;
static struct tablet_tool *tablet_capture;
static void cancel_pointer(void);
static void close_paint(void);
static void size_paint(int from_configure);
static int paint_content_height(int width);
static void clear_tablet_surface(struct wl_surface *surface);
static struct wl_callback *frame, *first_commit;
// Keep a second buffer available while the compositor holds the attached buffer.
static struct slot {
  ViewBacking backing;
  struct wl_buffer *b;
  uint32_t *pix;
  int w, h, busy;
} slots[2];
static ViewPresentation shown;
static int shown_scale, shown_title_height, shown_close_pressed, configure_pending;
static unsigned shown_title_theme;
static struct {
  struct wl_surface *surface;
  struct wl_proxy *xdg_surface, *toplevel, *decoration;
  struct wl_callback *frame;
  struct slot slots[2];
  int configured, pending, width, height, next_width, next_height, scale, preferred_scale;
  int bounds_w, bounds_h, min_w, min_h, content_height, measured_height, remeasure, constrained, resizing;
  int client_title, close_pressed;
} paint;
static struct {
  struct wl_surface *surface, *owner;
  struct wl_proxy *xdg, *role;
  struct wl_callback *frame;
  struct slot slots[2];
  int scale, ready, dirty, grabbed;
} popup;
enum { PAINT_PREFERRED_WIDTH = 760, TITLE_HEIGHT = 26, RESIZE_EDGE = 6, PAINT_GRIP_THRESHOLD = 8 };
static struct wl_surface *pointer_surface, *keyboard_surface, *menu_surface, *color_surface;
static struct wl_surface *chrome_capture;
static struct {
  struct wl_surface *origin;
  uint32_t serial;
  double x, y;
  int attempted;
} paint_grip;
static struct {
  struct wl_surface *icon;
  struct wl_buffer *buffer;
  struct wl_data_source *source;
  struct wl_data_offer *offer;
  uint32_t serial;
  int target, over_main;
} paint_drag;
static const char paint_drag_mime[] = "application/x-imtools-paint-dock";
static struct wl_data_offer *announced_offer, *hover_offer;
static int announced_paint_mime;
static int W, H, logical_w, logical_h, scale = 1, preferred_scale, bounds_w, bounds_h;
static int configured, running, pending, pw, ph, pressed, failed, drawn;
static int fullscreen, keyboard_focus, data_control, clipboard_only;
static int client_title = 1, close_pressed;
static uint32_t menu_click_serial;
static double mx, my, pinch_x, pinch_y, pinch_scale, menu_scroll;
static double menu_x, menu_y;
static char last_title[1024];
static struct xkb_context *key_context;
static struct xkb_state *key_state;
static struct view_popup menu;
static struct view_color_picker color;
static struct wl_data_device_manager *data_manager;
static struct wl_data_device *data_device;

static void paint_drop_target(int target) {
  if (paint_drag.target != target) {
    paint_drag.target = target;
    view_paint_drop_hint(target);
    pending = 1;
  }
}

static int image_title_height(void) { return client_title && !fullscreen ? TITLE_HEIGHT : 0; }
static int paint_title_height(void) { return paint.client_title ? TITLE_HEIGHT : 0; }

static void finish_paint_drag(void) {
  paint_drop_target(0);
  if (paint_drag.offer) {
    if (hover_offer == paint_drag.offer)
      hover_offer = NULL;
    wl_data_offer_destroy(paint_drag.offer);
  }
  if (paint_drag.source)
    wl_data_source_destroy(paint_drag.source);
  if (paint_drag.icon)
    wl_surface_destroy(paint_drag.icon);
  if (paint_drag.buffer)
    wl_buffer_destroy(paint_drag.buffer);
  memset(&paint_drag, 0, sizeof paint_drag);
}

struct clip_image {
  struct wl_data_source *source;
  uint8_t *bytes;
  size_t size;
  unsigned references;
};

enum { CLIP_WRITERS = 8, CLIP_TIMEOUT = 5000 };
static struct clip_image *clip_owner;
static struct clip_write {
  struct clip_image *image;
  size_t offset;
  int64_t deadline;
  int fd;
} clip_writes[CLIP_WRITERS];

static int64_t clock_ms(void) {
  struct timespec now = {0};
  return clock_gettime(CLOCK_MONOTONIC, &now) ? -1 : (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void clip_release(struct clip_image *image) {
  if (--image->references == 0) {
    free(image->bytes);
    free(image);
  }
}

static void clip_finish(struct clip_write *write) {
  close(write->fd);
  clip_release(write->image);
  write->image = NULL;
}

static void data_target(void *data, struct wl_data_source *source, const char *mime) {
  (void)data, (void)source, (void)mime;
}

static void data_send(void *data, struct wl_data_source *source, const char *mime, int fd) {
  (void)source;
  struct clip_image *image = data;
  if (!strcmp(mime, "image/png")) {
    for (int i = 0; i < CLIP_WRITERS; i++) {
      if (clip_writes[i].image)
        continue;
      int flags = fcntl(fd, F_GETFL);
      if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
        break;
      int64_t now = clock_ms();
      if (now < 0)
        break;
      image->references++;
      clip_writes[i] = (struct clip_write){image, 0, now + CLIP_TIMEOUT, fd};
      return;
    }
  }
  close(fd);
}

static void data_cancelled(void *data, struct wl_data_source *source) {
  struct clip_image *image = data;
  if (clip_owner == image)
    clip_owner = NULL;
  wl_data_source_destroy(source);
  clip_release(image);
}

static const struct wl_data_source_listener data_source_l = {
    .target = data_target, .send = data_send, .cancelled = data_cancelled};

static void paint_data_send(void *data, struct wl_data_source *source, const char *mime, int fd) {
  (void)data, (void)source, (void)mime;
  close(fd);
}
static void paint_data_end(void *data, struct wl_data_source *source) {
  (void)data;
  if (source == paint_drag.source)
    finish_paint_drag();
}
static void paint_data_drop(void *data, struct wl_data_source *source) { (void)data, (void)source; }
static void paint_data_action(void *data, struct wl_data_source *source, uint32_t action) {
  (void)data, (void)source, (void)action;
}
static const struct wl_data_source_listener paint_data_l = {.target = data_target,
                                                            .send = paint_data_send,
                                                            .cancelled = paint_data_end,
                                                            .dnd_drop_performed = paint_data_drop,
                                                            .dnd_finished = paint_data_end,
                                                            .action = paint_data_action};

static int copy_focused(uint8_t *bytes, size_t size, uint32_t serial) {
  if (!data_device || !keyboard_focus)
    return 0;
  struct clip_image *image = malloc(sizeof *image);
  if (!image)
    return 0;
  struct wl_data_source *source = wl_data_device_manager_create_data_source(data_manager);
  if (!source || wl_data_source_add_listener(source, &data_source_l, image) < 0) {
    if (source)
      wl_data_source_destroy(source);
    free(image);
    return 0;
  }
  *image = (struct clip_image){source, bytes, size, 1};
  wl_data_source_offer(source, "image/png");
  wl_data_device_set_selection(data_device, source, serial);
  if (clip_owner)
    data_cancelled(clip_owner, clip_owner->source);
  clip_owner = image;
  return 1;
}

static void copy_image(uint32_t serial) {
  uint8_t *bytes = NULL;
  size_t size = 0;
  int copied = 0;
  if (!view_copy_png(&bytes, &size)) {
    if (data_control && view_clipboard_owner_start(bytes, size, "wayland"))
      copied = 1;
    else if (copy_focused(bytes, size, serial)) {
      bytes = NULL;
      copied = 1;
    }
  }
  free(bytes);
  view_copy_status(copied);
}

static void offer_type(void *data, struct wl_data_offer *offer, const char *mime) {
  (void)data;
  if (offer == announced_offer && !strcmp(mime, paint_drag_mime))
    announced_paint_mime = 1;
}
static void offer_action(void *data, struct wl_data_offer *offer, uint32_t action) {
  (void)data, (void)offer, (void)action;
}
static const struct wl_data_offer_listener offer_l = {
    .offer = offer_type, .source_actions = offer_action, .action = offer_action};
static void device_offer(void *data, struct wl_data_device *device, struct wl_data_offer *offer) {
  (void)data, (void)device;
  if (announced_offer)
    wl_data_offer_destroy(announced_offer);
  announced_offer = offer;
  announced_paint_mime = 0;
  wl_data_offer_add_listener(offer, &offer_l, NULL);
}
static void device_selection(void *data, struct wl_data_device *device, struct wl_data_offer *offer) {
  (void)data, (void)device;
  if (offer == announced_offer)
    announced_offer = NULL;
  if (offer)
    wl_data_offer_destroy(offer);
}
static void drag_accept(wl_fixed_t x, wl_fixed_t y) {
  int target = paint_drag.over_main && view_paint_dock_target(wl_fixed_to_double(x) * scale,
                                                              (wl_fixed_to_double(y) - image_title_height()) * scale);
  if (paint_drag.offer && target != paint_drag.target)
    wl_data_offer_accept(paint_drag.offer, paint_drag.serial, target ? paint_drag_mime : NULL);
  paint_drop_target(target);
}
static void device_enter(void *data, struct wl_data_device *device, uint32_t serial, struct wl_surface *surface,
                         wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *offer) {
  (void)data, (void)device;
  int own_offer = offer && offer == announced_offer && announced_paint_mime && paint_drag.source;
  if (offer && offer == announced_offer)
    announced_offer = NULL;
  hover_offer = offer;
  if (own_offer) {
    paint_drag.offer = offer;
    paint_drag.serial = serial;
    paint_drag.over_main = surface == surf;
    if (paint_drag.over_main &&
        wl_proxy_get_version((struct wl_proxy *)offer) >= WL_DATA_OFFER_SET_ACTIONS_SINCE_VERSION)
      wl_data_offer_set_actions(offer, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
    drag_accept(x, y);
  }
}
static void device_leave(void *data, struct wl_data_device *device) {
  (void)data, (void)device;
  if (hover_offer)
    wl_data_offer_destroy(hover_offer);
  hover_offer = NULL;
  paint_drag.offer = NULL;
  paint_drag.over_main = 0;
  paint_drop_target(0);
}
static void device_motion(void *data, struct wl_data_device *device, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
  (void)data, (void)device, (void)time;
  drag_accept(x, y);
}
static void device_drop(void *data, struct wl_data_device *device) {
  (void)data, (void)device;
  struct wl_data_offer *offer = paint_drag.offer;
  if (!offer || !paint_drag.target)
    return;
  if (wl_proxy_get_version((struct wl_proxy *)offer) >= WL_DATA_OFFER_FINISH_SINCE_VERSION)
    wl_data_offer_finish(offer);
  close_paint();
}
static const struct wl_data_device_listener data_device_l = {.data_offer = device_offer,
                                                             .enter = device_enter,
                                                             .leave = device_leave,
                                                             .motion = device_motion,
                                                             .drop = device_drop,
                                                             .selection = device_selection};

static int dispatch(struct wl_display *display) {
  int dispatched = wl_display_dispatch_pending(display);
  if (dispatched)
    return dispatched;
  if (wl_display_prepare_read(display) < 0)
    return 0;
  int flushed = wl_display_flush(display);
  if (flushed < 0 && errno != EAGAIN) {
    wl_display_cancel_read(display);
    return -1;
  }
  struct pollfd fds[1 + CLIP_WRITERS] = {{wl_display_get_fd(display), POLLIN | (flushed < 0 ? POLLOUT : 0), 0}};
  int timeout = clipboard_only               ? -1
                : view_color_native_active() ? 16
                : view_work_pending()        ? VIEW_WORK_TICK_MS
                                             : VIEW_THEME_POLL_MS;
  int64_t now = clock_ms();
  for (int i = 0; i < CLIP_WRITERS; i++) {
    struct clip_write *writer = &clip_writes[i];
    fds[i + 1].fd = -1;
    if (!writer->image)
      continue;
    if (now < 0 || now >= writer->deadline) {
      clip_finish(writer);
      continue;
    }
    fds[i + 1] = (struct pollfd){writer->fd, POLLOUT, 0};
    int wait = (int)(writer->deadline - now);
    if (timeout < 0 || wait < timeout)
      timeout = wait;
  }
  if (clipboard_only && !clip_owner && timeout < 0) {
    wl_display_cancel_read(display);
    return 0;
  }
  int ready = clipboard_only ? poll(fds, 1 + CLIP_WRITERS, timeout) : view_theme_wait(fds, 1 + CLIP_WRITERS, timeout);
  if (ready <= 0 || !(fds[0].revents & POLLIN))
    wl_display_cancel_read(display);
  else if (wl_display_read_events(display) < 0)
    return -1;
  if (ready < 0)
    return errno == EINTR ? 0 : -1;
  if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
    return -1;
  now = clock_ms();
  for (int i = 0; i < CLIP_WRITERS; i++) {
    struct clip_write *writer = &clip_writes[i];
    if (!writer->image || !fds[i + 1].revents)
      continue;
    if (fds[i + 1].revents == POLLOUT) {
      size_t bytes = writer->image->size - writer->offset;
      ssize_t sent = write(writer->fd, writer->image->bytes + writer->offset, bytes < 65536 ? bytes : 65536);
      if (sent > 0) {
        writer->offset += (size_t)sent;
        writer->deadline = now + CLIP_TIMEOUT;
        if (writer->offset < writer->image->size)
          continue;
      } else if (sent < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
        continue;
    }
    clip_finish(writer);
  }
  return wl_display_dispatch_pending(display);
}

static struct wl_display *clipboard_display;

static void serve_focused(int ready, const struct clipboard_payload *unused) {
  (void)unused;
  int flushed = wl_display_flush(clipboard_display);
  if (flushed < 0 && errno != EAGAIN)
    return;
  clipboard_started(ready);
  for (;;) {
    int active = clip_owner != NULL;
    for (int i = 0; i < CLIP_WRITERS; i++)
      active |= clip_writes[i].image != NULL;
    if (!active || dispatch(clipboard_display) < 0)
      return;
  }
}

static void retain_focused(struct wl_display *display) {
  int fds[1 + CLIP_WRITERS] = {wl_display_get_fd(display)};
  size_t count = 1;
  for (int i = 0; i < CLIP_WRITERS; i++)
    if (clip_writes[i].image)
      fds[count++] = clip_writes[i].fd;
  if (!clip_owner && count == 1)
    return;
  view_unload();
  clipboard_display = display;
  clipboard_start_retaining(serve_focused, NULL, fds, count);
  clipboard_display = NULL;
}

static void resize_buffer(void) {
  if (!configured)
    return;
  if (logical_w > INT_MAX / scale || logical_h > INT_MAX / scale) {
    failed = 1, running = 0;
    return;
  }
  int w = logical_w * scale, h = logical_h * scale;
  view_ui_scale(scale);
  if (w != W || h != H) {
    W = w, H = h;
    if (frame) {
      wl_callback_destroy(frame);
      frame = NULL;
    }
  }
  view_resize(W, H - image_title_height() * scale);
  pending = 1;
}

static struct output {
  struct output *next;
  struct wl_output *proxy;
  uint32_t name;
  int scale, entered, paint_entered, mode_w, mode_h, rotated;
} *outputs;

static void update_paint_scale(void) {
  int next = paint.preferred_scale ? paint.preferred_scale : 1;
  if (!paint.preferred_scale)
    for (struct output *o = outputs; o; o = o->next)
      if (o->paint_entered && o->scale > next)
        next = o->scale;
  if (!paint.surface ||
      wl_proxy_get_version((struct wl_proxy *)paint.surface) < WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
    next = 1;
  paint.remeasure = paint.surface != NULL;
  if (paint.scale != next) {
    paint.scale = next;
    if (paint_grip.origin == paint.surface)
      paint_grip.origin = NULL;
    paint.close_pressed = 0;
    view_paint_pointer(VIEW_POINTER_CANCEL, -1, -1);
    if (paint.frame) {
      wl_callback_destroy(paint.frame);
      paint.frame = NULL;
    }
    paint.pending = 1;
  }
}

static void update_scale(void) {
  int next = preferred_scale ? preferred_scale : 1;
  if (!preferred_scale)
    for (struct output *o = outputs; o; o = o->next)
      if (o->entered && o->scale > next)
        next = o->scale;
  if (surf && wl_proxy_get_version((struct wl_proxy *)surf) < WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
    next = 1;
  if (scale != next) {
    scale = next;
    cancel_pointer();
    resize_buffer();
  }
}

static void surface_output(struct wl_surface *surface, struct wl_output *proxy, int entered) {
  for (struct output *o = outputs; o; o = o->next)
    if (o->proxy == proxy) {
      if (surface == paint.surface) {
        o->paint_entered = entered;
        update_paint_scale();
      } else {
        o->entered = entered;
        update_scale();
      }
      return;
    }
}
static void surface_enter(void *d, struct wl_surface *s, struct wl_output *o) {
  (void)d;
  surface_output(s, o, 1);
}
static void surface_leave(void *d, struct wl_surface *s, struct wl_output *o) {
  (void)d;
  surface_output(s, o, 0);
}
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
static void surface_scale(void *d, struct wl_surface *s, int32_t factor) {
  (void)d;
  if (s == paint.surface) {
    paint.preferred_scale = factor;
    update_paint_scale();
  } else {
    preferred_scale = factor;
    update_scale();
  }
}
static void surface_transform(void *d, struct wl_surface *s, uint32_t transform) { (void)d, (void)s, (void)transform; }
#endif
static const struct wl_surface_listener surface_l = {
    .enter = surface_enter,
    .leave = surface_leave,
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
    .preferred_buffer_scale = surface_scale,
    .preferred_buffer_transform = surface_transform,
#endif
};
static void output_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t w, int32_t h, int32_t subpixel,
                            const char *make, const char *model, int32_t transform) {
  (void)o, (void)x, (void)y, (void)w, (void)h, (void)subpixel, (void)make, (void)model;
  ((struct output *)d)->rotated = transform == WL_OUTPUT_TRANSFORM_90 || transform == WL_OUTPUT_TRANSFORM_270 ||
                                  transform == WL_OUTPUT_TRANSFORM_FLIPPED_90 ||
                                  transform == WL_OUTPUT_TRANSFORM_FLIPPED_270;
}
static void output_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {
  (void)o, (void)refresh;
  if (flags & WL_OUTPUT_MODE_CURRENT) {
    struct output *out = d;
    out->mode_w = w;
    out->mode_h = h;
  }
}
static void output_done(void *d, struct wl_output *o) {
  (void)d, (void)o;
  update_scale();
  if (paint.surface)
    update_paint_scale();
}
static void output_scale(void *d, struct wl_output *o, int32_t factor) {
  (void)o;
  ((struct output *)d)->scale = factor;
}
static const struct wl_output_listener output_l = {
    .geometry = output_geometry, .mode = output_mode, .done = output_done, .scale = output_scale};

static void released(void *d, struct wl_buffer *b) {
  (void)b;
  ((struct slot *)d)->busy = 0;
}
static const struct wl_buffer_listener buffer_l = {released};
static void frame_done(void *d, struct wl_callback *cb, uint32_t t) {
  (void)t;
  wl_callback_destroy(cb);
  *(struct wl_callback **)d = NULL;
}
static const struct wl_callback_listener frame_l = {frame_done};
static void first_commit_done(void *d, struct wl_callback *cb, uint32_t serial) {
  (void)d, (void)serial;
  wl_callback_destroy(cb);
  first_commit = NULL;
  view_ready();
}
static const struct wl_callback_listener first_commit_l = {first_commit_done};
static struct wl_shm_pool *shm_pool(size_t size, uint32_t **pixels) {
  char name[] = "/tmp/im-wl-XXXXXX";
  int fd = mkstemp(name);
  if (fd < 0)
    return NULL;
  unlink(name);
  uint32_t *map = ftruncate(fd, (off_t)size) ? MAP_FAILED : mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  struct wl_shm_pool *pool = map == MAP_FAILED ? NULL : wl_shm_create_pool(shm, fd, (int32_t)size);
  close(fd);
  if (!pool) {
    if (map != MAP_FAILED)
      munmap(map, size);
    return NULL;
  }
  *pixels = map;
  return pool;
}

static void release_slot(struct slot *s) {
  if (s->b) {
    view_backing_close(&s->backing);
    wl_buffer_destroy(s->b);
    munmap(s->pix, (size_t)s->w * s->h * sizeof *s->pix);
    *s = (struct slot){0};
  }
}

static struct slot *ready_slot(struct slot pair[2]) {
  return !pair[0].busy ? &pair[0] : !pair[1].busy ? &pair[1] : NULL;
}

static int resize_slot(struct slot *s, int w, int h) {
  if (s->b && s->w == w && s->h == h)
    return 1;
  size_t size = view_framebuffer_bytes(w, h);
  if (!size)
    return 0;
  release_slot(s);
  struct wl_shm_pool *pool = shm_pool(size, &s->pix);
  if (!pool)
    return 0;
  s->b = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
  wl_shm_pool_destroy(pool);
  if (!s->b) {
    munmap(s->pix, size);
    return 0;
  }
  wl_buffer_add_listener(s->b, &buffer_l, s);
  s->w = w;
  s->h = h;
  return 1;
}

static int present(struct wl_surface *surface, struct wl_callback **callback, struct slot *buffer, int scale_factor,
                   const ViewRect *regions, int count) {
  *callback = wl_surface_frame(surface);
  if (!*callback)
    return 0;
  wl_callback_add_listener(*callback, &frame_l, callback);
  if (wl_proxy_get_version((struct wl_proxy *)surface) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
    wl_surface_set_buffer_scale(surface, scale_factor);
  wl_surface_attach(surface, buffer->b, 0, 0);
  for (int i = 0; i < count; i++) {
    ViewRect r = regions[i];
#ifdef WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION
    if (wl_proxy_get_version((struct wl_proxy *)surface) >= WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION) {
      wl_surface_damage_buffer(surface, r.x, r.y, r.w, r.h);
      continue;
    }
#endif
    int x = r.x / scale_factor, y = r.y / scale_factor;
    int right = (r.x + r.w + scale_factor - 1) / scale_factor;
    int bottom = (r.y + r.h + scale_factor - 1) / scale_factor;
    wl_surface_damage(surface, x, y, right - x, bottom - y);
  }
  wl_surface_commit(surface);
  buffer->busy = 1;
  return 1;
}

#include "wayland_popup.h"

static void start_paint_drag(uint32_t serial) {
  if (!data_device || paint_drag.source)
    return;
  struct wl_data_source *source = wl_data_device_manager_create_data_source(data_manager);
  if (!source)
    return;
  paint_drag.source = source;
  wl_data_source_add_listener(source, &paint_data_l, NULL);
  wl_data_source_offer(source, paint_drag_mime);
  if (wl_proxy_get_version((struct wl_proxy *)source) >= WL_DATA_SOURCE_SET_ACTIONS_SINCE_VERSION)
    wl_data_source_set_actions(source, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
  enum { w = 32, h = 14 };
  uint32_t *pixels;
  struct wl_shm_pool *pool = shm_pool(w * h * sizeof *pixels, &pixels);
  if (pool) {
    const ViewTheme *theme = view_theme();
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        int dot = x >= 8 && x <= 23 && (x - 8) % 5 < 2 && (y == 4 || y == 5 || y == 8 || y == 9);
        pixels[y * w + x] = x == 0 || x == w - 1 || y == 0 || y == h - 1 ? theme->border
                            : dot                                        ? theme->accent
                                                                         : theme->panel;
      }
    paint_drag.buffer = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    munmap(pixels, w * h * sizeof *pixels);
    if (paint_drag.buffer)
      paint_drag.icon = wl_compositor_create_surface(comp);
  }
  wl_data_device_start_drag(data_device, source, paint.surface, paint_drag.icon, serial);
  if (paint_drag.icon) {
    wl_surface_attach(paint_drag.icon, paint_drag.buffer, 0, 0);
    wl_surface_damage(paint_drag.icon, 0, 0, w, h);
    wl_surface_commit(paint_drag.icon);
  }
}

static void draw_chrome(struct slot *buffer, int s, const char *label, int pressed_close) {
  const ViewTheme *theme = view_theme();
  int w = buffer->w / s, h = TITLE_HEIGHT;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      uint32_t pixel = x == 0 || y == 0 || x == w - 1 || y == h - 1 ? theme->border : theme->panel;
      if (x >= w - h) {
        int dx = x - w + 13, dy = y - h / 2;
        if (pressed_close && x < w - 1 && y > 0 && y < h - 1)
          pixel = theme->selection;
        if (abs(dx) < 4 && (dx == dy || dx == -dy))
          pixel = pressed_close ? theme->selection_text : theme->text;
      }
      for (int j = 0; j < s; j++)
        for (int i = 0; i < s; i++)
          buffer->pix[(size_t)(y * s + j) * buffer->w + x * s + i] = pixel;
    }
  if (w > h + 16) {
    struct paint_font font;
    paint_font_open(&font, buffer->pix, buffer->w, 0, h * s, s);
    font.left_aligned = 1;
    paint_font_draw(&font, 10 * s, s, (w - h - 16) * s, (h - 2) * s, label, PAINT_FONT_BUTTON, theme->text);
    paint_font_close(&font);
  }
}

static void redraw_paint(void) {
  if (paint.configured &&
      (paint.remeasure || (paint.pending && !paint.frame && paint_content_height(paint.width) != paint.content_height)))
    size_paint(0);
  if (!paint.configured || !paint.pending || paint.frame)
    return;
  struct slot *buffer = ready_slot(paint.slots);
  if (!buffer)
    return;
  int s = paint.scale, title = paint_title_height();
  if (paint.width > INT_MAX / s || paint.height > INT_MAX / s || title >= paint.height ||
      !resize_slot(buffer, paint.width * s, paint.height * s)) {
    close_paint();
    return;
  }
  int w = buffer->w, h = buffer->h;
  if (title)
    draw_chrome(buffer, s, "Paint", paint.close_pressed);
  view_paint_render(buffer->pix + (size_t)title * s * w, w, h - title * s, s);
  if (menu_surface == paint.surface)
    view_popup_draw(&menu, buffer->pix, w, h, s);
  if (color_surface == paint.surface)
    view_color_draw(&color, buffer->pix, w, h, s);
  paint.pending = 0;
  ViewRect damage = {0, 0, w, h};
  if (!present(paint.surface, &paint.frame, buffer, s, &damage, 1))
    close_paint();
}

static void toplevel_icon(void) {
  enum { edge = VIEW_ICON_EDGE, count = edge * edge };
  if (!icon_manager)
    return;
  struct wl_proxy *icon = wl_proxy_marshal_constructor(icon_manager, 1, &icon_if, NULL);
  if (!icon)
    return;
  wl_proxy_marshal(icon, 1, app_id);
  const size_t size = count * sizeof(uint32_t);
  struct wl_buffer *buffer = NULL;
  uint32_t *pixels = NULL;
  uint8_t *rgba = view_icon_rgba();
  struct wl_shm_pool *pool = rgba ? shm_pool(size, &pixels) : NULL;
  if (pool) {
    // wl_shm ARGB8888 uses premultiplied alpha.
    for (int i = 0; i < count; i++) {
      const unsigned char *p = rgba + 4 * i;
      uint32_t a = p[3];
      uint32_t r = (p[0] * a + 127) / 255, g = (p[1] * a + 127) / 255, b = (p[2] * a + 127) / 255;
      pixels[i] = a << 24 | r << 16 | g << 8 | b;
    }
    buffer = wl_shm_pool_create_buffer(pool, 0, edge, edge, edge * 4, WL_SHM_FORMAT_ARGB8888);
    if (buffer) {
      wl_proxy_marshal(icon, 2, buffer, 1);
      wl_proxy_marshal(icon, 2, buffer, 2);
    }
    wl_shm_pool_destroy(pool);
    munmap(pixels, size);
  }
  free(rgba);
  wl_proxy_marshal(icon_manager, 2, top, icon);
  wl_proxy_marshal(icon, 0);
  wl_proxy_destroy(icon);
  if (buffer)
    wl_buffer_destroy(buffer);
}

static void redraw(struct wl_display *display) {
  if (!configured || !pending || frame)
    return;
  struct slot *s = ready_slot(slots);
  if (!s)
    return;
  pending = 0;
  if (!resize_slot(s, W, H)) {
    failed = 1, running = 0;
    return;
  }
  int title_height = image_title_height() * scale;
  if (title_height >= H) {
    failed = 1, running = 0;
    return;
  }
  view_render_backing(&s->backing, s->pix + (size_t)title_height * W, W, H - title_height);
  const char *title = view_title();
  int title_changed = strcmp(last_title, title) != 0;
  unsigned title_theme = view_theme_revision();
  if (title_height)
    draw_chrome(s, scale, title, close_pressed);
  if ((menu.open && menu_surface == surf) || (color.open && color_surface == surf))
    s->backing.scene = s->backing.rendered.scene = 0;
  if (menu_surface == surf)
    view_popup_draw(&menu, s->pix, W, H, scale);
  if (color_surface == surf)
    view_color_draw(&color, s->pix, W, H, scale);
  if (title_changed) {
    snprintf(last_title, sizeof last_title, "%s", title);
    wl_proxy_marshal(top, 2, title);
  }
  ViewRect damage[VIEW_DAMAGE_MAX + 1];
  int count;
  if (configure_pending || !shown.scene || !s->backing.rendered.scene || shown_scale != scale ||
      shown_title_height != title_height) {
    damage[0] = (ViewRect){0, 0, W, H};
    count = 1;
  } else {
    count = view_presentation_damage(&shown, &s->backing.rendered, damage);
    for (int i = 0; i < count; i++)
      damage[i].y += title_height;
    if (title_height && (title_changed || shown_close_pressed != close_pressed || shown_title_theme != title_theme))
      damage[count++] = (ViewRect){0, 0, W, title_height};
  }
  if (!count)
    return;
  if (!present(surf, &frame, s, scale, damage, count)) {
    failed = 1, running = 0;
    return;
  }
  shown = s->backing.rendered;
  shown_scale = scale;
  shown_title_height = title_height;
  shown_close_pressed = close_pressed;
  shown_title_theme = title_theme;
  configure_pending = 0;
  if (!drawn) {
    // Use a display sync because hidden surfaces may never receive a frame callback.
    first_commit = wl_display_sync(display);
    if (!first_commit) {
      failed = 1, running = 0;
      return;
    }
    wl_callback_add_listener(first_commit, &first_commit_l, NULL);
  }
  drawn = 1;
}

static void ping(void *d, struct wl_proxy *p, uint32_t serial) {
  (void)d;
  wl_proxy_marshal(p, 3, serial);
}
static void resize_menu(struct wl_surface *surface, int width, int height) {
  if (menu.open && menu_surface == surface && (menu.window_w != width || menu.window_h != height))
    view_popup_resize(&menu, width, height, menu_x, menu_y);
}
static void surf_configure(void *d, struct wl_proxy *p, uint32_t serial) {
  (void)d;
  wl_proxy_marshal(p, 4, serial);
  configure_pending = 1;
  if (!configured) {
    int max_w = 1600, max_h = 1000;
    for (const struct output *o = outputs; o; o = o->next)
      if (o->mode_w > 0 && o->mode_h > 0 && o->scale > 0) {
        max_w = (int)((o->rotated ? o->mode_h : o->mode_w) * .9 / o->scale);
        max_h = (int)((o->rotated ? o->mode_w : o->mode_h) * .9 / o->scale);
        break;
      }
    if (bounds_w > 0)
      max_w = bounds_w;
    if (bounds_h > 0)
      max_h = bounds_h;
    double fit = fmin(1, fmin((double)max_w / logical_w, (double)max_h / logical_h));
    logical_w = (int)fmin(max_w, fmax(320, logical_w * fit));
    logical_h = (int)fmin(max_h, fmax(220, logical_h * fit));
    if (logical_w < 1)
      logical_w = 1;
    if (logical_h < 1)
      logical_h = 1;
  }
  if (pw > 0)
    logical_w = pw;
  if (ph > 0)
    logical_h = ph;
  configured = 1;
  resize_buffer();
  resize_menu(surf, logical_w, logical_h);
}
static void top_configure(void *d, struct wl_proxy *p, int32_t w, int32_t h, struct wl_array *s) {
  (void)d, (void)p;
  pw = w, ph = h;
  fullscreen = 0;
  uint32_t *state;
  wl_array_for_each(state, s) if (*state == 2) fullscreen = 1;
}
static void top_close(void *d, struct wl_proxy *p) {
  (void)d, (void)p;
  running = 0;
}
static void top_bounds(void *d, struct wl_proxy *p, int32_t w, int32_t h) {
  (void)d, (void)p;
  bounds_w = w, bounds_h = h;
}
static void (*wm_l[])(void) = {(void (*)(void))ping};
static void (*surf_l[])(void) = {(void (*)(void))surf_configure};
static void (*top_l[])(void) = {(void (*)(void))top_configure, (void (*)(void))top_close, (void (*)(void))top_bounds};

static void paint_limits(int *width, int *height) {
  *width = paint.bounds_w > 0 ? paint.bounds_w : INT_MAX;
  *height = paint.bounds_h > 0 ? paint.bounds_h : INT_MAX;
  const struct output *selected = NULL;
  for (const struct output *o = outputs; o; o = o->next) {
    if (o->mode_w <= 0 || o->mode_h <= 0 || o->scale <= 0)
      continue;
    if (o->paint_entered) {
      selected = o;
      break;
    }
    if (!selected || o->entered)
      selected = o;
  }
  if (selected) {
    int w = (selected->rotated ? selected->mode_h : selected->mode_w) / selected->scale;
    int h = (selected->rotated ? selected->mode_w : selected->mode_h) / selected->scale;
    *width = (int)fmax(1, fmin(*width, w));
    *height = (int)fmax(1, fmin(*height, h));
  }
}

static int paint_content_height(int width) {
  if (width > INT_MAX / paint.scale)
    return 0;
  int h = view_paint_height(width * paint.scale, paint.scale);
  return h / paint.scale + (h % paint.scale != 0);
}

static int paint_minimum_width(int maximum) {
  int low = 1, high = maximum < PAINT_PREFERRED_WIDTH ? maximum : PAINT_PREFERRED_WIDTH;
  while (low < high) {
    int middle = low + (high - low) / 2;
    if (paint_content_height(middle))
      high = middle;
    else
      low = middle + 1;
  }
  return low;
}

static void size_paint(int from_configure) {
  int max_w, max_h;
  paint_limits(&max_w, &max_h);
  int min_w = paint_minimum_width(max_w);
  int requested_w = from_configure ? paint.next_width : 0;
  int requested_h = from_configure ? paint.next_height : 0;
  int width = paint.configured ? paint.width : (int)fmin(logical_w, PAINT_PREFERRED_WIDTH);
  if (requested_w > 0)
    width = requested_w;
  if (!paint.constrained)
    width = (int)fmax(paint.resizing && requested_w > 0 ? 1 : min_w, fmin(width, max_w));

  int content = paint_content_height(width);
  int measured = paint_title_height() + (content > 0 ? content : 1);
  int min_h = measured < max_h ? measured : max_h;
  int height = min_h;
  if (paint.constrained && requested_h > 0)
    height = requested_h;
  else if (paint.constrained && paint.configured)
    height = paint.height;
  else if (paint.configured &&
           (paint.height > paint.measured_height || (requested_h > 0 && requested_h != paint.height)))
    height = (int)fmax(min_h, fmin(requested_h > 0 ? requested_h : paint.height, max_h));
  if (paint.resizing && requested_h > 0 && height > requested_h)
    height = requested_h;
  if (min_w != paint.min_w || min_h != paint.min_h) {
    wl_proxy_marshal(paint.toplevel, 8, min_w, min_h);
    paint.min_w = min_w;
    paint.min_h = min_h;
  }
  if (paint.frame && (width != paint.width || height != paint.height)) {
    wl_callback_destroy(paint.frame);
    paint.frame = NULL;
  }
  paint.width = width;
  paint.height = height;
  paint.content_height = content;
  paint.measured_height = min_h;
  paint.remeasure = 0;
  paint.pending = 1;
  resize_menu(paint.surface, width, height);
}

static void paint_surface_configure(void *d, struct wl_proxy *p, uint32_t serial) {
  (void)d;
  wl_proxy_marshal(p, 4, serial);
  size_paint(1);
  paint.configured = 1;
}

static void paint_top_configure(void *d, struct wl_proxy *p, int32_t w, int32_t h, struct wl_array *states) {
  (void)d, (void)p;
  paint.next_width = w;
  paint.next_height = h;
  paint.constrained = paint.resizing = 0;
  uint32_t *state;
  wl_array_for_each(state, states) {
    paint.constrained |= *state == 1 || *state == 2 || (*state >= 5 && *state <= 8);
    paint.resizing |= *state == 3;
  }
}

static void paint_top_close(void *d, struct wl_proxy *p) {
  (void)d, (void)p;
  close_paint();
}

static void paint_top_bounds(void *d, struct wl_proxy *p, int32_t w, int32_t h) {
  (void)d, (void)p;
  paint.bounds_w = w;
  paint.bounds_h = h;
  paint.remeasure = 1;
}

static void decoration_mode(void *d, struct wl_proxy *p, uint32_t mode) {
  (void)d;
  if (p == paint.decoration) {
    paint.client_title = mode != 2;
    paint.remeasure = 1;
  } else if (p == deco) {
    client_title = mode != 2;
    resize_buffer();
  }
}

static void (*paint_surface_l[])(void) = {(void (*)(void))paint_surface_configure};
static void (*paint_top_l[])(void) = {(void (*)(void))paint_top_configure, (void (*)(void))paint_top_close,
                                      (void (*)(void))paint_top_bounds};
static void (*decoration_l[])(void) = {(void (*)(void))decoration_mode};

static struct wl_proxy *decorate(struct wl_proxy *toplevel) {
  struct wl_proxy *decoration = dm ? wl_proxy_marshal_constructor(dm, 1, &deco_if, NULL, toplevel) : NULL;
  if (decoration) {
    wl_proxy_add_listener(decoration, decoration_l, NULL);
    wl_proxy_marshal(decoration, 1, 2u);
  }
  return decoration;
}

static void release_color_parent(void) {
  if (color_parent) {
    wl_proxy_marshal(color_parent, 0);
    wl_proxy_destroy(color_parent);
    color_parent = NULL;
  }
}
static void native_color(const char *handle) {
  if (!view_color_native_open(0, handle)) {
    release_color_parent();
    if (color_surface == paint.surface &&
        (paint.width < VIEW_COLOR_PICKER_WIDTH || paint.height - paint_title_height() < VIEW_COLOR_PICKER_HEIGHT))
      color_surface = surf;
    view_color_open(&color);
    pending = paint.pending = 1;
  }
}
static void exported_handle(void *data, struct wl_proxy *proxy, const char *handle) {
  (void)data;
  if (proxy == color_parent)
    native_color(handle);
}
static void (*exported_events[])(void) = {(void (*)(void))exported_handle};
static void open_color(void) {
  if (view_color_native_active() || color_parent)
    return;
  if (exporter)
    color_parent = wl_proxy_marshal_constructor_versioned(exporter, 1, &exported_if, 1, NULL, color_surface);
  if (color_parent)
    wl_proxy_add_listener(color_parent, exported_events, NULL);
  else
    native_color(NULL);
}
static void close_paint(void) {
  if (paint.surface && paint.surface == color_surface) {
    view_color_native_close();
    release_color_parent();
    view_color_cancel();
  }
  if (popup.surface && popup.owner == paint.surface)
    dismiss_popup();
  finish_paint_drag();
  if (paint.surface) {
    clear_tablet_surface(paint.surface);
    if (paint_grip.origin == paint.surface)
      paint_grip.origin = NULL;
    if (chrome_capture == paint.surface)
      chrome_capture = NULL;
    if (pointer_surface == paint.surface)
      pointer_surface = NULL, pressed = 0;
    if (keyboard_surface == paint.surface)
      keyboard_surface = NULL, keyboard_focus = 0;
    if (menu_surface == paint.surface)
      menu_surface = NULL, menu.open = 0;
    if (color_surface == paint.surface)
      color_surface = NULL, view_color_dismiss(&color);
  }
  if (paint.frame)
    wl_callback_destroy(paint.frame);
  for (int i = 0; i < 2; i++)
    release_slot(&paint.slots[i]);
  if (paint.decoration)
    wl_proxy_marshal(paint.decoration, 0), wl_proxy_destroy(paint.decoration);
  if (paint.toplevel)
    wl_proxy_marshal(paint.toplevel, 0), wl_proxy_destroy(paint.toplevel);
  if (paint.xdg_surface)
    wl_proxy_marshal(paint.xdg_surface, 0), wl_proxy_destroy(paint.xdg_surface);
  if (paint.surface)
    wl_surface_destroy(paint.surface);
  memset(&paint, 0, sizeof paint);
  for (struct output *o = outputs; o; o = o->next)
    o->paint_entered = 0;
  view_paint_set_detached(0);
  pending = 1;
}

static void open_paint(void) {
  if (paint.surface)
    return;
  paint.surface = wl_compositor_create_surface(comp);
  if (!paint.surface)
    return;
  wl_surface_add_listener(paint.surface, &surface_l, NULL);
  uint32_t version = wl_proxy_get_version(wm);
  paint.xdg_surface = wl_proxy_marshal_constructor_versioned(wm, 2, &xdg_surface_if, version, NULL, paint.surface);
  if (!paint.xdg_surface) {
    close_paint();
    return;
  }
  wl_proxy_add_listener(paint.xdg_surface, paint_surface_l, NULL);
  paint.toplevel = wl_proxy_marshal_constructor_versioned(paint.xdg_surface, 1, &xdg_toplevel_if, version, NULL);
  if (!paint.toplevel) {
    close_paint();
    return;
  }
  wl_proxy_add_listener(paint.toplevel, paint_top_l, NULL);
  wl_proxy_marshal(paint.toplevel, 1, top);
  wl_proxy_marshal(paint.toplevel, 2, "Paint");
  wl_proxy_marshal(paint.toplevel, 3, app_id);
  paint.scale = scale;
  paint.client_title = 1;
  paint.decoration = decorate(paint.toplevel);
  size_paint(0);
  wl_surface_commit(paint.surface);
  view_paint_set_detached(1);
  pending = 1;
}

static void run_key(int key, uint32_t serial, struct wl_surface *source, int pointer_input) {
  int r = view_key(key);
  if (r < 0)
    running = 0;
  else {
    if (r == VIEW_EXPORT)
      view_export_default();
    else if (r == VIEW_COPY)
      copy_image(serial);
    else if (r == VIEW_BRUSH_PICKER || r == VIEW_ADD_MENU) {
      int floating = view_paint_detached() && paint.surface;
      ViewRect a = {8, 8, 1, 1};
      if (r == VIEW_ADD_MENU ? view_add_anchor(floating, &a) : view_brush_anchor(floating, -1, -1, &a)) {
        int factor = floating ? paint.scale : scale;
        a = (ViewRect){a.x / factor, a.y / factor + (floating ? paint_title_height() : image_title_height()),
                       (int)fmax(1, a.w / factor), (int)fmax(1, a.h / factor)};
      }
      open_page(floating ? paint.surface : surf, pointer_input ? serial : 0, a,
                r == VIEW_ADD_MENU ? VIEW_MENU_ADD_SWATCH : VIEW_MENU_BRUSH_TYPE);
    } else if (r == VIEW_BRUSH_COLOR) {
      color_surface = source && source == paint.surface ? paint.surface : surf;
      open_color();
    } else if (r == VIEW_PAINT_DOCK) {
      if (paint.surface)
        close_paint();
      else
        open_paint();
    } else if (r == VIEW_FULLSCREEN) {
      if (fullscreen)
        wl_proxy_marshal(top, 12);
      else
        wl_proxy_marshal(top, 11, NULL);
    }
    if (r)
      pending = paint.pending = 1;
  }
}

static void open_menu(struct wl_surface *surface, uint32_t serial, double x, double y) {
  if (!surface || (surface != surf && surface != paint.surface))
    return;
  dismiss_popup();
  view_color_dismiss(&color);
  int factor = surface == paint.surface ? paint.scale : scale;
  int title = surface == paint.surface ? paint_title_height() : image_title_height();
  if (view_paint_context(surface == paint.surface, x * factor, (y - title) * factor)) {
    open_page(surface, serial, (ViewRect){(int)x, (int)y, 1, 1}, VIEW_MENU_SWATCH);
    return;
  }
  menu_scroll = 0;
  cancel_pointer();
  menu_surface = surface;
  menu_x = x;
  menu_y = y;
  int floating = surface == paint.surface;
  view_popup_open(&menu, floating ? paint.width : logical_w, floating ? paint.height : logical_h, x, y);
  pending = paint.pending = 1;
}

static int key_mod(const char *name) {
  return key_state && xkb_state_mod_name_is_active(key_state, name, XKB_STATE_MODS_EFFECTIVE) > 0;
}
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t f, int32_t fd, uint32_t size) {
  (void)d, (void)k;
  xkb_state_unref(key_state);
  key_state = NULL;
  char *data =
      f == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size ? mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
  close(fd);
  if (data == MAP_FAILED)
    return;
  if (!data[size - 1]) {
    struct xkb_keymap *map = xkb_keymap_new_from_string(key_context, data, XKB_KEYMAP_FORMAT_TEXT_V1, 0);
    if (map) {
      key_state = xkb_state_new(map);
      xkb_keymap_unref(map);
    }
  }
  munmap(data, size);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) {
  (void)d, (void)k, (void)s, (void)keys;
  keyboard_surface = sf;
  keyboard_focus = sf == surf || sf == paint.surface || sf == popup.surface;
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {
  (void)d, (void)k, (void)s;
  keyboard_focus = 0;
  if (popup.surface && !popup.grabbed && sf == popup.owner)
    dismiss_popup();
  if (!popup.surface)
    menu.open = 0;
  if (color_surface == sf)
    view_color_dismiss(&color);
  keyboard_surface = NULL;
  cancel_pointer();
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t key, uint32_t state) {
  (void)d, (void)k, (void)t;
  if (!key_state || state != WL_KEYBOARD_KEY_STATE_PRESSED || key_mod(XKB_MOD_NAME_LOGO))
    return;
  xkb_keysym_t sym = xkb_state_key_get_one_sym(key_state, key + 8);
  if (sym == XKB_KEY_Menu || (sym == XKB_KEY_F10 && key_mod(XKB_MOD_NAME_SHIFT))) {
    open_menu(keyboard_surface, 0, 12, 12);
    view_popup_key(&menu, K_HOME);
    return;
  }
  static const struct {
    xkb_keysym_t a, keypad;
    int command;
  } keys[] = {{XKB_KEY_Left, XKB_KEY_KP_Left, K_LEFT}, {XKB_KEY_Right, XKB_KEY_KP_Right, K_RIGHT},
              {XKB_KEY_Up, XKB_KEY_KP_Up, K_UP},       {XKB_KEY_Down, XKB_KEY_KP_Down, K_DOWN},
              {XKB_KEY_Home, XKB_KEY_KP_Home, K_HOME}, {XKB_KEY_End, XKB_KEY_KP_End, K_END},
              {XKB_KEY_Return, XKB_KEY_KP_Enter, '\r'}};
  int command = 0;
  if (key_mod(XKB_MOD_NAME_CTRL)) {
    sym = xkb_keysym_to_lower(sym);
    if (sym == XKB_KEY_c)
      command = K_COPY;
    else if (sym == XKB_KEY_z)
      command = key_mod(XKB_MOD_NAME_SHIFT) ? K_REDO : K_UNDO;
    else if (sym == XKB_KEY_y)
      command = K_REDO;
    else if (sym == XKB_KEY_s)
      command = 's';
  } else {
    uint32_t ch = xkb_keysym_to_utf32(sym);
    if (ch && ch < 128)
      command = (int)ch;
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
      if (sym == keys[i].a || sym == keys[i].keypad) {
        command = keys[i].command;
        break;
      }
  }
  if (menu.open) {
    command = view_popup_key(&menu, command);
    popup.dirty = 1;
    pending = paint.pending = 1;
  } else if (color.open) {
    view_color_key(&color, command);
    command = 0;
    pending = paint.pending = 1;
  }
  if (command)
    run_key(command, s, keyboard_surface, 0);
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b, uint32_t c, uint32_t g) {
  (void)d, (void)k, (void)s;
  if (key_state)
    xkb_state_update_mask(key_state, a, b, c, 0, 0, g);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {
  (void)d, (void)k, (void)rate, (void)delay;
}
static const struct wl_keyboard_listener kb_l = {.keymap = kb_keymap,
                                                 .enter = kb_enter,
                                                 .leave = kb_leave,
                                                 .key = kb_key,
                                                 .modifiers = kb_mods,
                                                 .repeat_info = kb_repeat};
static void cancel_pointer(void) {
  pressed = 0;
  pinch_scale = 0;
  tablet_capture = NULL;
  paint_grip.origin = NULL;
  chrome_capture = NULL;
  close_pressed = paint.close_pressed = 0;
  if (paint.surface)
    view_paint_pointer(VIEW_POINTER_CANCEL, 0, 0);
  view_pointer(VIEW_POINTER_CANCEL, 0, 0);
  pending = paint.pending = 1;
}

static double pointer_time(uint32_t time) {
  static uint32_t last;
  static double elapsed;
  static int seen;
  if (seen)
    elapsed += (int32_t)(time - last);
  else
    elapsed = time, seen = 1;
  last = time;
  return elapsed;
}

static double image_y(double y) { return (y - image_title_height()) * scale; }
static double paint_y(double y) { return (y - paint_title_height()) * paint.scale; }

static int chrome_button(struct wl_surface *surface, int down, uint32_t serial, double x, double y) {
  int floating = surface == paint.surface;
  int width = floating ? paint.width : logical_w, height = floating ? paint.height : logical_h;
  int title = floating ? paint_title_height() : image_title_height();
  int *closed = floating ? &paint.close_pressed : &close_pressed;
  int on_close = x >= width - TITLE_HEIGHT && x < width && y >= RESIZE_EDGE && y < title;
  if (!down && chrome_capture == surface) {
    chrome_capture = NULL;
    int close = *closed && on_close;
    *closed = 0;
    pending = paint.pending = 1;
    if (close) {
      if (floating)
        close_paint();
      else
        running = 0;
    }
    return 1;
  }
  if (!title || !down || x < 0 || y < 0 || x >= width || y >= height)
    return 0;
  struct wl_proxy *toplevel = floating ? paint.toplevel : top;
  // The xdg_toplevel.resize_edge values combine the vertical and horizontal edges for corners.
  unsigned edge = y < RESIZE_EDGE ? 1 : y >= height - RESIZE_EDGE ? 2 : 0;
  edge |= x < RESIZE_EDGE ? 4 : !on_close && x >= width - RESIZE_EDGE ? 8 : 0;
  if (!edge && y >= title)
    return 0;
  chrome_capture = surface;
  if (edge)
    wl_proxy_marshal(toplevel, 6, seat, serial, edge);
  else if (on_close)
    *closed = 1, pending = paint.pending = 1;
  else
    wl_proxy_marshal(toplevel, 5, seat, serial);
  return 1;
}

static int grip_dragged(double x, double y) {
  return hypot(x - paint_grip.x, y - paint_grip.y) >= PAINT_GRIP_THRESHOLD;
}

static void pointer_motion(struct wl_surface *surface, double x, double y, double time, double pressure, int down) {
  if (chrome_capture == surface)
    return;
  if (paint_grip.origin == surface) {
    if (surface == paint.surface && !paint_grip.attempted && grip_dragged(x, y)) {
      paint_grip.attempted = 1;
      if (!tablet_capture) {
        paint_grip.origin = NULL;
        pressed = 0;
        view_paint_hover(-1, -1);
        paint.pending = 1;
      }
      if (data_device)
        start_paint_drag(paint_grip.serial);
      else if (!tablet_capture)
        wl_proxy_marshal(paint.toplevel, 5, seat, paint_grip.serial);
    }
    return;
  }
  if (menu.open && menu_surface == surface) {
    int row = view_popup_at(&menu, x, y);
    if (row != menu.row)
      popup.dirty = pending = paint.pending = 1;
    menu.row = row;
  } else if (!color.open || color_surface != surface) {
    if (surface == paint.surface) {
      if (down) {
        view_paint_pointer(VIEW_POINTER_MOVE, x * paint.scale, paint_y(y));
        paint.pending = 1;
      } else
        paint.pending |= view_paint_hover(x * paint.scale, paint_y(y));
      return;
    }
    if (down)
      view_pointer_sample(VIEW_POINTER_MOVE, x * scale, image_y(y), time, pressure), pending = 1;
    else
      pending |= view_hover(x * scale, image_y(y));
  }
}

static int pointer_button(struct wl_surface *surface, int down, uint32_t serial, double x, double y, double time,
                          double pressure) {
  int floating = surface == paint.surface;
  if (down)
    menu_click_serial = serial;
  if (popup.surface && surface != popup.surface) {
    if (down)
      dismiss_popup();
    return 0;
  }
  if (!down && paint_grip.origin == surface) {
    int dragged = paint_grip.attempted || grip_dragged(x, y);
    paint_grip.origin = NULL;
    if (!dragged && floating)
      close_paint();
    else if (!floating)
      open_paint();
    return dragged && floating;
  }
  if (menu.open && menu_surface == surface) {
    int command = view_popup_button(&menu, down, x, y);
    popup.dirty = 1;
    if (command)
      run_key(command, menu_click_serial, surface, 1);
  } else if (color.open && color_surface == surface) {
    if (down) {
      if (floating)
        view_color_click(&color, paint.width * paint.scale, paint.height * paint.scale, paint.scale, x * paint.scale,
                         y * paint.scale);
      else
        view_color_click(&color, W, H, scale, x * scale, y * scale);
    }
  } else if (!chrome_button(surface, down, serial, x, y)) {
    int hit_grip = floating ? view_paint_grip(x * paint.scale, paint_y(y))
                            : !paint.surface && view_paint_grip(x * scale, image_y(y));
    if (down && hit_grip) {
      paint_grip.origin = surface;
      paint_grip.serial = serial;
      paint_grip.x = x;
      paint_grip.y = y;
      paint_grip.attempted = 0;
      return 0;
    }
    if (down) {
      ViewRect anchor;
      double u = x * (floating ? paint.scale : scale), v = floating ? paint_y(y) : image_y(y);
      if (view_add_anchor(floating, &anchor) && u >= anchor.x && u < anchor.x + anchor.w && v >= anchor.y &&
          v < anchor.y + anchor.h) {
        run_key(K_PALETTE_ADD_MENU, serial, surface, !tablet_capture);
        return 0;
      }
      if (view_brush_anchor(floating, u, v, &anchor) && u >= anchor.x && u < anchor.x + anchor.w && v >= anchor.y &&
          v < anchor.y + anchor.h) {
        run_key(K_BRUSH_PICKER, serial, surface, !tablet_capture);
        return 0;
      }
    }
    int phase = down ? (key_mod(XKB_MOD_NAME_ALT) ? VIEW_POINTER_PAN_DOWN : VIEW_POINTER_DOWN) : VIEW_POINTER_UP;
    int command = floating ? view_paint_pointer(phase, x * paint.scale, paint_y(y))
                           : view_pointer_sample(phase, x * scale, image_y(y), time, pressure);
    if (command)
      run_key(command, menu_click_serial, surface, 0);
  }
  pending = paint.pending = 1;
  return 0;
}

static void pt_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
  (void)d, (void)p, (void)s;
  if (paint_drag.source &&
      wl_proxy_get_version((struct wl_proxy *)paint_drag.source) < WL_DATA_SOURCE_DND_FINISHED_SINCE_VERSION)
    finish_paint_drag();
  pointer_surface = sf;
  mx = wl_fixed_to_double(x), my = wl_fixed_to_double(y);
  if (!tablet_capture && (sf == surf || sf == paint.surface || sf == popup.surface))
    pointer_motion(sf, mx, my, 0, -1, 0);
}
static void pt_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
  (void)d, (void)p, (void)s;
  if (sf != pointer_surface)
    return;
  pointer_surface = NULL;
  pinch_scale = 0;
  if (!tablet_capture)
    cancel_pointer();
}
static void pt_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
  (void)d, (void)p;
  mx = wl_fixed_to_double(x), my = wl_fixed_to_double(y);
  if (tablet_capture || !pointer_surface || paint_drag.source)
    return;
  pointer_motion(pointer_surface, mx, my, pointer_time(t), -1, pressed);
}
static void pt_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t state) {
  (void)d, (void)p;
  struct wl_surface *surface = pointer_surface;
  if (tablet_capture || !surface || (surface != surf && surface != paint.surface && surface != popup.surface))
    return;
  int down = state == WL_POINTER_BUTTON_STATE_PRESSED;
  enum { LEFT_BUTTON = 0x110, RIGHT_BUTTON = 0x111 };
  if (down && paint_drag.source)
    finish_paint_drag();
  if (b == RIGHT_BUTTON && down)
    open_menu(surface, s, mx, my);
  else if (b == LEFT_BUTTON && (down || pressed)) {
    pressed = down;
    pointer_button(surface, down, s, mx, my, pointer_time(t), -1);
  }
}
static struct {
  double x, y, steps;
  uint32_t source;
} scroll;
static void pt_frame(void *d, struct wl_pointer *p) {
  (void)d, (void)p;
  int title = pointer_surface == paint.surface ? paint_title_height() : image_title_height();
  int scrolling_menu = menu.open && menu_surface == pointer_surface;
  int picker_captures = color.open && color_surface == pointer_surface;
  if (!pointer_surface || tablet_capture || picker_captures || paint_grip.origin || paint_drag.source ||
      chrome_capture || (!scrolling_menu && my < title)) {
  } else if (scrolling_menu) {
    menu_scroll += scroll.steps ? scroll.steps * 3 : scroll.y / 10;
    int rows = (int)menu_scroll;
    if (rows) {
      view_popup_scroll(&menu, rows);
      popup.dirty = 1;
      menu_scroll -= rows;
      pending = paint.pending = 1;
    }
  } else if (pointer_surface == paint.surface) {
    double steps = scroll.x ? scroll.x / 24 : scroll.steps ? scroll.steps : scroll.y / 24;
    if (steps && view_paint_scroll(mx * paint.scale, paint_y(my), steps))
      pending = paint.pending = 1;
  } else if ((scroll.x || scroll.y || scroll.steps) && view_controls_scroll(mx * scale, image_y(my),
                                                                            scroll.x       ? scroll.x / 24
                                                                            : scroll.steps ? scroll.steps
                                                                                           : scroll.y / 24)) {
    pending = 1;
  } else if (scroll.source == WL_POINTER_AXIS_SOURCE_FINGER || scroll.source == WL_POINTER_AXIS_SOURCE_CONTINUOUS) {
    if (scroll.x || scroll.y)
      view_drag(-scroll.x * scale, -scroll.y * scale), pending = 1;
  } else {
    if (scroll.x)
      view_drag(-scroll.x * scale, 0), pending = 1;
    double steps = scroll.steps ? scroll.steps : scroll.y / 10;
    if (steps)
      view_zoom(pow(1.25, -steps), mx * scale, image_y(my)), pending = 1;
  }
  scroll.x = scroll.y = scroll.steps = 0;
  scroll.source = WL_POINTER_AXIS_SOURCE_WHEEL;
}
static void pt_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
  (void)d, (void)t;
  if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
    scroll.y += wl_fixed_to_double(v);
  else if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL)
    scroll.x += wl_fixed_to_double(v);
  if (wl_proxy_get_version((struct wl_proxy *)p) < WL_POINTER_FRAME_SINCE_VERSION)
    pt_frame(d, p);
}
static void pt_axis_source(void *d, struct wl_pointer *p, uint32_t source) {
  (void)d, (void)p;
  scroll.source = source;
}
static void pt_axis_stop(void *d, struct wl_pointer *p, uint32_t time, uint32_t axis) {
  (void)d, (void)p, (void)time, (void)axis;
}
static void pt_axis_discrete(void *d, struct wl_pointer *p, uint32_t axis, int32_t steps) {
  (void)d, (void)p;
  if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
    scroll.steps += steps;
}
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
static void pt_axis_value120(void *d, struct wl_pointer *p, uint32_t axis, int32_t value) {
  (void)d, (void)p;
  if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
    scroll.steps += value / 120.0;
}
#endif
static const struct wl_pointer_listener pt_l = {
    .enter = pt_enter,
    .leave = pt_leave,
    .motion = pt_motion,
    .button = pt_button,
    .axis = pt_axis,
    .frame = pt_frame,
    .axis_source = pt_axis_source,
    .axis_stop = pt_axis_stop,
    .axis_discrete = pt_axis_discrete,
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
    .axis_value120 = pt_axis_value120,
#endif
};
static void pinch_begin(void *d, struct wl_proxy *p, uint32_t serial, uint32_t time, struct wl_surface *surface,
                        uint32_t fingers) {
  (void)d, (void)p, (void)serial, (void)time, (void)fingers;
  if (surface == surf && !pressed && !tablet_capture && !menu.open && !color.open && my >= image_title_height() &&
      !view_controls_over(mx * scale, image_y(my)))
    pinch_x = mx, pinch_y = my, pinch_scale = 1;
}
static void pinch_update(void *d, struct wl_proxy *p, uint32_t time, wl_fixed_t x, wl_fixed_t y, wl_fixed_t scaling,
                         wl_fixed_t rotation) {
  (void)d, (void)p, (void)time, (void)rotation;
  if (!pinch_scale || pressed || tablet_capture || menu.open || color.open)
    return;
  double dx = wl_fixed_to_double(x), dy = wl_fixed_to_double(y), next_scale = wl_fixed_to_double(scaling);
  view_drag(dx * scale, dy * scale);
  pinch_x += dx, pinch_y += dy;
  if (next_scale > 0)
    view_zoom(next_scale / pinch_scale, pinch_x * scale, image_y(pinch_y)), pinch_scale = next_scale;
  pending = 1;
}
static void pinch_end(void *d, struct wl_proxy *p, uint32_t serial, uint32_t time, int32_t cancelled) {
  (void)d, (void)p, (void)serial, (void)time, (void)cancelled;
  pinch_scale = 0;
}
static void (*pinch_l[])(void) = {(void (*)(void))pinch_begin, (void (*)(void))pinch_update, (void (*)(void))pinch_end};
struct tablet_tool {
  struct tablet_tool *next;
  struct wl_proxy *proxy, *device;
  struct wl_surface *surface;
  double x, y, pressure;
  uint32_t serial, dock_release;
  int pressure_axis, has_position, has_pressure, changed, leaving, down, up, menu_down, dock_pending;
};

static struct tablet_tool *tablet_tools;

static int tablet_in_proximity(void) {
  for (const struct tablet_tool *tool = tablet_tools; tool; tool = tool->next)
    if (tool->device)
      return 1;
  return 0;
}

static void tablet_tool_leave(struct tablet_tool *tool) {
  tool->device = NULL;
  tool->surface = NULL;
  tool->has_position = tool->has_pressure = 0;
  if (tablet_capture == tool || (!tablet_capture && !pressed && !tablet_in_proximity()))
    cancel_pointer();
}

static void clear_tablet_surface(struct wl_surface *surface) {
  for (struct tablet_tool *tool = tablet_tools; tool; tool = tool->next)
    if (tool->surface == surface) {
      tool->device = NULL;
      tool->surface = NULL;
      tool->has_position = tool->has_pressure = 0;
      if (tablet_capture == tool)
        tablet_capture = NULL;
    }
}

static void tablet_tool_destroy(struct tablet_tool *tool) {
  if (tool->device)
    tablet_tool_leave(tool);
  struct tablet_tool **link = &tablet_tools;
  while (*link != tool)
    link = &(*link)->next;
  *link = tool->next;
  wl_proxy_marshal(tool->proxy, 1);
  wl_proxy_destroy(tool->proxy);
  free(tool);
}

static void tablet_tool_frame(struct tablet_tool *tool, uint32_t t) {
  if (tool->dock_pending && (uint32_t)(t - tool->dock_release) > 160)
    tool->dock_pending = 0;
  if (tool->device && tool->has_position) {
    double time = pointer_time(t);
    double pressure = tool->has_pressure ? tool->pressure : -1;
    // If the compositor rejects tablet drag serials, use the first image-surface sample after pen release.
    if (tool->dock_pending && tool->surface == surf && !tool->leaving && !tool->down) {
      tool->dock_pending = 0;
      if (view_paint_dock_target(tool->x * scale, image_y(tool->y)))
        close_paint();
    }
    if (tool->menu_down && !tool->leaving && (!tablet_capture || tablet_capture == tool))
      open_menu(tool->surface, tool->serial, tool->x, tool->y);
    if (tool->down && !tool->leaving && !tablet_capture) {
      tool->dock_pending = 0;
      if (pressed)
        cancel_pointer();
      tablet_capture = tool;
      pinch_scale = 0;
      pointer_motion(tool->surface, tool->x, tool->y, time, pressure, 0);
      pointer_button(tool->surface, 1, tool->serial, tool->x, tool->y, time, pressure);
    } else if (!pressed && !tool->up && tool->changed && (!tablet_capture || tablet_capture == tool) && !tool->leaving)
      pointer_motion(tool->surface, tool->x, tool->y, time, pressure, tablet_capture == tool);
    if (tool->up && tablet_capture == tool) {
      tablet_capture = NULL;
      tool->dock_pending = pointer_button(tool->surface, 0, tool->serial, tool->x, tool->y, time, pressure);
      tool->dock_release = t;
    }
  }
  if (tool->leaving)
    tablet_tool_leave(tool);
  tool->changed = tool->leaving = tool->down = tool->up = tool->menu_down = 0;
}

static int tablet_tool_dispatch(const void *data, void *target, uint32_t opcode, const struct wl_message *message,
                                union wl_argument *args) {
  (void)data, (void)message;
  struct tablet_tool *tool = wl_proxy_get_user_data(target);
  switch (opcode) {
  case TABLET_TOOL_CAPABILITY:
    if (args[0].u == TABLET_CAPABILITY_PRESSURE)
      tool->pressure_axis = 1;
    break;
  case TABLET_TOOL_REMOVED:
    tablet_tool_destroy(tool);
    break;
  case TABLET_TOOL_PROXIMITY_IN:
    if (tool->device)
      tablet_tool_leave(tool);
    if ((struct wl_surface *)args[2].o == surf || (struct wl_surface *)args[2].o == paint.surface ||
        (struct wl_surface *)args[2].o == popup.surface) {
      tool->device = (struct wl_proxy *)args[1].o;
      tool->surface = (struct wl_surface *)args[2].o;
    }
    break;
  case TABLET_TOOL_PROXIMITY_OUT:
    tool->leaving = 1;
    break;
  case TABLET_TOOL_DOWN:
    tool->serial = args[0].u, tool->down = 1;
    break;
  case TABLET_TOOL_UP:
    tool->up = 1;
    break;
  case TABLET_TOOL_MOTION:
    if (tool->device) {
      tool->x = wl_fixed_to_double(args[0].f), tool->y = wl_fixed_to_double(args[1].f);
      tool->has_position = tool->changed = 1;
    }
    break;
  case TABLET_TOOL_PRESSURE:
    if (tool->device && tool->pressure_axis) {
      tool->pressure = fmin(args[0].u, TABLET_PRESSURE_MAX) / TABLET_PRESSURE_MAX;
      tool->has_pressure = tool->changed = 1;
    }
    break;
  case TABLET_TOOL_BUTTON:
    if (args[2].u == 1 && (args[1].u == 0x14b || args[1].u == 0x111))
      tool->menu_down = 1;
    break;
  case TABLET_TOOL_FRAME:
    tablet_tool_frame(tool, args[0].u);
    break;
  }
  return 0;
}

// The tablet seat owns tablets and pads. Each pad also owns its protocol children.
struct tablet_object {
  struct tablet_object *next, *children;
  struct wl_proxy *proxy;
  const struct wl_interface *interface;
};

static struct tablet_object *tablet_objects;

static unsigned tablet_object_destructor(const struct wl_interface *interface) {
  return interface == &tablet_pad_if || interface == &tablet_ring_if || interface == &tablet_strip_if;
}

static void tablet_object_destroy(struct tablet_object **link) {
  struct tablet_object *object = *link;
  while (object->children)
    tablet_object_destroy(&object->children);
  if (object->interface == &tablet_device_if)
    for (struct tablet_tool *tool = tablet_tools; tool; tool = tool->next)
      if (tool->device == object->proxy)
        tablet_tool_leave(tool);
  *link = object->next;
  wl_proxy_marshal(object->proxy, tablet_object_destructor(object->interface));
  wl_proxy_destroy(object->proxy);
  free(object);
}

static void tablet_object_add(struct tablet_object **list, struct wl_proxy *proxy,
                              const struct wl_interface *interface);

static int tablet_object_dispatch(const void *data, void *target, uint32_t opcode, const struct wl_message *message,
                                  union wl_argument *args) {
  (void)data, (void)opcode;
  struct tablet_object *object = wl_proxy_get_user_data(target);
  if (message->signature[0] == 'n')
    tablet_object_add(&object->children, (struct wl_proxy *)args[0].o, message->types[0]);
  else if (!strcmp(message->name, "removed")) {
    struct tablet_object **link = &tablet_objects;
    while (*link != object)
      link = &(*link)->next;
    tablet_object_destroy(link);
  }
  return 0;
}

static void tablet_object_add(struct tablet_object **list, struct wl_proxy *proxy,
                              const struct wl_interface *interface) {
  struct tablet_object *object = calloc(1, sizeof *object);
  if (object) {
    object->next = *list;
    object->proxy = proxy;
    object->interface = interface;
    *list = object;
    wl_proxy_add_dispatcher(proxy, tablet_object_dispatch, NULL, object);
  } else {
    wl_proxy_marshal(proxy, tablet_object_destructor(interface));
    wl_proxy_destroy(proxy);
    failed = 1;
  }
}

static int tablet_seat_dispatch(const void *data, void *target, uint32_t opcode, const struct wl_message *message,
                                union wl_argument *args) {
  (void)data, (void)target, (void)opcode;
  struct wl_proxy *proxy = (struct wl_proxy *)args[0].o;
  if (message->types[0] != &tablet_tool_if) {
    tablet_object_add(&tablet_objects, proxy, message->types[0]);
    return 0;
  }
  struct tablet_tool *tool = calloc(1, sizeof *tool);
  if (tool) {
    tool->next = tablet_tools;
    tool->proxy = proxy;
    tablet_tools = tool;
    wl_proxy_add_dispatcher(proxy, tablet_tool_dispatch, NULL, tool);
  } else {
    wl_proxy_marshal(proxy, 1);
    wl_proxy_destroy(proxy);
    failed = 1;
  }
  return 0;
}

static void bind_tablet(void) {
  if (seat && tablet_manager && !tablet_seat && !clipboard_only) {
    tablet_seat = wl_proxy_marshal_constructor(tablet_manager, 0, &tablet_seat_if, NULL, seat);
    if (tablet_seat)
      wl_proxy_add_dispatcher(tablet_seat, tablet_seat_dispatch, NULL, NULL);
  }
}

static void destroy_tablet_seat(void) {
  while (tablet_tools)
    tablet_tool_destroy(tablet_tools);
  while (tablet_objects)
    tablet_object_destroy(&tablet_objects);
  if (tablet_seat) {
    wl_proxy_marshal(tablet_seat, 0);
    wl_proxy_destroy(tablet_seat);
    tablet_seat = NULL;
  }
}

static void destroy_tablet_manager(void) {
  destroy_tablet_seat();
  if (tablet_manager) {
    wl_proxy_marshal(tablet_manager, 1);
    wl_proxy_destroy(tablet_manager);
    tablet_manager = NULL;
  }
}

static struct wl_keyboard *kbd;
static struct wl_pointer *ptr;
static void bind_pinch(void) {
  if (ptr && gestures && !pinch) {
    pinch = wl_proxy_marshal_constructor(gestures, 1, &pinch_if, NULL, ptr);
    if (pinch)
      wl_proxy_add_listener(pinch, pinch_l, NULL);
  }
}
static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
  (void)d;
  if (clipboard_only)
    return;
  if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !kbd)
    kbd = wl_seat_get_keyboard(s), wl_keyboard_add_listener(kbd, &kb_l, NULL);
  else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && kbd) {
    if (wl_proxy_get_version((struct wl_proxy *)kbd) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
      wl_keyboard_release(kbd);
    else
      wl_keyboard_destroy(kbd);
    kbd = NULL;
    keyboard_focus = 0;
    keyboard_surface = NULL;
    xkb_state_unref(key_state);
    key_state = NULL;
  }
  if ((caps & WL_SEAT_CAPABILITY_POINTER) && !ptr) {
    ptr = wl_seat_get_pointer(s), wl_pointer_add_listener(ptr, &pt_l, NULL);
    bind_pinch();
  } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && ptr) {
    if (pinch) {
      wl_proxy_marshal(pinch, 0);
      wl_proxy_destroy(pinch);
      pinch = NULL;
    }
    if (wl_proxy_get_version((struct wl_proxy *)ptr) >= WL_POINTER_RELEASE_SINCE_VERSION)
      wl_pointer_release(ptr);
    else
      wl_pointer_destroy(ptr);
    ptr = NULL;
    pointer_surface = NULL;
    pinch_scale = 0;
    finish_paint_drag();
    memset(&scroll, 0, sizeof scroll);
    if (!tablet_capture)
      cancel_pointer();
  }
}
static void seat_name(void *d, struct wl_seat *s, const char *name) { (void)d, (void)s, (void)name; }
static const struct wl_seat_listener seat_l = {.capabilities = seat_caps, .name = seat_name};
static void global(void *d, struct wl_registry *r, uint32_t name, const char *type, uint32_t v) {
  (void)d;
  if (!strcmp(type, "wl_compositor")) {
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
    const uint32_t compositor_version = WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION;
#elif defined(WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION)
    const uint32_t compositor_version = WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION;
#else
    const uint32_t compositor_version = WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION;
#endif
    comp = wl_registry_bind(r, name, &wl_compositor_interface, v < compositor_version ? v : compositor_version);
  } else if (!strcmp(type, "wl_output")) {
    struct output *o = calloc(1, sizeof *o);
    if (o) {
      o->proxy = wl_registry_bind(r, name, &wl_output_interface, v < 2 ? v : 2);
      o->name = name;
      o->scale = 1;
      o->next = outputs;
      outputs = o;
      wl_output_add_listener(o->proxy, &output_l, o);
    }
  } else if (!strcmp(type, "wl_shm"))
    shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
  else if (!strcmp(type, "wl_seat") && !seat) {
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
    const uint32_t max_seat_version = WL_POINTER_AXIS_VALUE120_SINCE_VERSION;
#else
    const uint32_t max_seat_version = WL_POINTER_FRAME_SINCE_VERSION;
#endif
    seat = wl_registry_bind(r, name, &wl_seat_interface, v < max_seat_version ? v : max_seat_version);
    seat_name_id = name;
    wl_seat_add_listener(seat, &seat_l, NULL);
    bind_tablet();
  } else if (!strcmp(type, tablet_manager_if.name) && !tablet_manager && !clipboard_only) {
    tablet_manager = wl_registry_bind(r, name, &tablet_manager_if, 1);
    tablet_manager_id = name;
    bind_tablet();
  } else if (!strcmp(type, gestures_if.name)) {
    gestures = wl_registry_bind(r, name, &gestures_if, 1);
    bind_pinch();
  } else if (!strcmp(type, wl_data_device_manager_interface.name) && !data_manager) {
    data_manager = wl_registry_bind(r, name, &wl_data_device_manager_interface, v < 3 ? v : 3);
  } else if (!strcmp(type, "ext_data_control_manager_v1") || !strcmp(type, "zwlr_data_control_manager_v1")) {
    data_control = 1;
  } else if (!strcmp(type, icon_mgr_if.name))
    icon_manager = wl_registry_bind(r, name, &icon_mgr_if, 1);
  else if (!strcmp(type, exporter_if.name) && !exporter)
    exporter = wl_registry_bind(r, name, &exporter_if, 1);
  else if (!strcmp(type, "xdg_wm_base"))
    wm = wl_registry_bind(r, name, &wm_if, v < 4 ? v : 4), wl_proxy_add_listener(wm, wm_l, NULL);
  else if (!strcmp(type, "zxdg_decoration_manager_v1"))
    dm = wl_registry_bind(r, name, &dm_if, 1);
}
static void global_remove(void *d, struct wl_registry *r, uint32_t name) {
  (void)d, (void)r;
  if (tablet_manager && name == tablet_manager_id) {
    destroy_tablet_manager();
    return;
  }
  if (seat && name == seat_name_id) {
    destroy_tablet_seat();
    seat_caps(NULL, seat, 0);
    if (wl_proxy_get_version((struct wl_proxy *)seat) >= WL_SEAT_RELEASE_SINCE_VERSION)
      wl_seat_release(seat);
    else
      wl_seat_destroy(seat);
    seat = NULL;
    return;
  }
  for (struct output **link = &outputs; *link; link = &(*link)->next) {
    struct output *o = *link;
    if (o->name == name) {
      *link = o->next;
      wl_output_destroy(o->proxy);
      free(o);
      update_scale();
      if (paint.surface)
        update_paint_scale();
      return;
    }
  }
}
static const struct wl_registry_listener registry_l = {global, global_remove};

int view_wayland(void) {
  struct wl_display *d = wl_display_connect(NULL);
  if (!d)
    return -1;
  key_context = xkb_context_new(0);
  if (!key_context) {
    wl_display_disconnect(d);
    return -1;
  }
  struct wl_registry *registry = wl_display_get_registry(d);
  if (registry)
    wl_registry_add_listener(registry, &registry_l, NULL);
  int status = -1;
  struct sigaction ignore = {.sa_handler = SIG_IGN}, previous;
  sigemptyset(&ignore.sa_mask);
  int ignore_pipe = sigaction(SIGPIPE, &ignore, &previous) == 0;
  if (!registry || wl_display_roundtrip(d) < 0 || !comp || !shm || !wm)
    goto done;
  view_theme_bind(view_theme_wayland_refresh, NULL);
  if (ignore_pipe && seat && data_manager) {
    data_device = wl_data_device_manager_get_data_device(data_manager, seat);
    if (data_device)
      wl_data_device_add_listener(data_device, &data_device_l, NULL);
  }
  int iw, ih;
  view_image_size(&iw, &ih);
  logical_w = iw, logical_h = ih, running = 1;
  surf = wl_compositor_create_surface(comp);
  if (!surf)
    goto done;
  wl_surface_add_listener(surf, &surface_l, NULL);
  uint32_t xdg_version = wl_proxy_get_version(wm);
  xsurf = wl_proxy_marshal_constructor_versioned(wm, 2, &xdg_surface_if, xdg_version, NULL, surf);
  if (!xsurf)
    goto done;
  wl_proxy_add_listener(xsurf, surf_l, NULL);
  top = wl_proxy_marshal_constructor_versioned(xsurf, 1, &xdg_toplevel_if, xdg_version, NULL);
  if (!top)
    goto done;
  wl_proxy_add_listener(top, top_l, NULL);
  wl_proxy_marshal(top, 3, app_id);
  wl_proxy_marshal(top, 8, 320, 220);
  toplevel_icon();
  deco = decorate(top);
  wl_surface_commit(surf);
  status = 0;
  while (running) {
    int changed = view_theme_linux_tick();
    changed |= view_work_changed();
    if (view_color_native_poll()) {
      release_color_parent();
      changed = 1;
    }
    if (changed)
      pending = paint.pending = 1;
    if (paint.surface && !view_paint_visible()) {
      close_paint();
      view_paint_set_detached(1);
    } else if (!paint.surface && view_paint_detached() && view_paint_visible())
      open_paint();
    redraw(d);
    redraw_paint();
    popup_redraw();
    if (running && (status = dispatch(d)) < 0)
      break;
  }
done:
  view_color_native_close();
  release_color_parent();
  if (exporter) {
    wl_proxy_marshal(exporter, 0);
    wl_proxy_destroy(exporter);
    exporter = NULL;
  }
  view_theme_bind(NULL, NULL);
  dismiss_popup();
  close_paint();
  if (hover_offer) {
    wl_data_offer_destroy(hover_offer);
    hover_offer = NULL;
  }
  if (announced_offer) {
    wl_data_offer_destroy(announced_offer);
    announced_offer = NULL;
  }
  if (first_commit)
    wl_callback_destroy(first_commit);
  if (frame)
    wl_callback_destroy(frame);
  for (int i = 0; i < 2; i++)
    release_slot(&slots[i]);
  destroy_tablet_manager();
  seat_caps(NULL, seat, 0);
  clipboard_only = 1;
  if (deco)
    wl_proxy_marshal(deco, 0), wl_proxy_destroy(deco);
  if (top)
    wl_proxy_marshal(top, 0), wl_proxy_destroy(top);
  if (xsurf)
    wl_proxy_marshal(xsurf, 0), wl_proxy_destroy(xsurf);
  if (surf)
    wl_surface_destroy(surf);
  if (wm)
    wl_proxy_marshal(wm, 0), wl_proxy_destroy(wm);
  if (registry)
    wl_registry_destroy(registry);
  while (outputs) {
    struct output *o = outputs;
    outputs = o->next;
    wl_output_destroy(o->proxy);
    free(o);
  }
  xkb_state_unref(key_state);
  xkb_context_unref(key_context);
  key_state = NULL;
  key_context = NULL;
  if (!failed && drawn && status >= 0)
    retain_focused(d);
  // After clipboard handoff, only the child may write to the shared socket.
  if (clip_owner) {
    wl_proxy_destroy((struct wl_proxy *)clip_owner->source);
    clip_release(clip_owner);
  }
  for (int i = 0; i < CLIP_WRITERS; i++)
    if (clip_writes[i].image)
      clip_finish(&clip_writes[i]);
  if (data_device)
    wl_data_device_destroy(data_device);
  if (data_manager)
    wl_data_device_manager_destroy(data_manager);
  if (ignore_pipe)
    sigaction(SIGPIPE, &previous, NULL);
  wl_display_disconnect(d);
  return failed || !drawn || status < 0 ? -1 : 0;
}
