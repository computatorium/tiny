#ifndef IMTOOLS_WAYLAND_CLIPBOARD_H
#define IMTOOLS_WAYLAND_CLIPBOARD_H

#include "clipboard_process.h"
#include <stdint.h>
#include <time.h>
#include <wayland-client.h>

static const struct wl_interface dc_source_iface, dc_device_iface, dc_offer_iface;
static const struct wl_interface *dc_source_type[] = {&dc_source_iface},
                                 *dc_device_type[] = {&dc_device_iface, &wl_seat_interface},
                                 *dc_offer_type[] = {&dc_offer_iface};
static const struct wl_message dc_mgr_req[] = {
    {"create_data_source", "n", dc_source_type}, {"get_data_device", "no", dc_device_type}, {"destroy", "", NULL}};
static const struct wl_message dc_device_req[] = {{"set_selection", "?o", dc_source_type}, {"destroy", "", NULL}};
static const struct wl_message dc_device_ev[] = {{"data_offer", "n", dc_offer_type},
                                                 {"selection", "?o", dc_offer_type},
                                                 {"finished", "", NULL},
                                                 {"primary_selection", "?o", dc_offer_type}};
static const struct wl_message dc_source_req[] = {{"offer", "s", NULL}, {"destroy", "", NULL}};
static const struct wl_message dc_source_ev[] = {{"send", "sh", NULL}, {"cancelled", "", NULL}};
static const struct wl_message dc_offer_req[] = {{"receive", "sh", NULL}, {"destroy", "", NULL}};
static const struct wl_message dc_offer_ev[] = {{"offer", "s", NULL}};
static const struct wl_interface ext_dc_iface = {"ext_data_control_manager_v1", 1, 3, dc_mgr_req, 0, NULL};
static const struct wl_interface wlr_dc_iface = {"zwlr_data_control_manager_v1", 1, 3, dc_mgr_req, 0, NULL};
static const struct wl_interface dc_device_iface = {"ext_data_control_device_v1", 1, 2, dc_device_req, 4, dc_device_ev};
static const struct wl_interface dc_source_iface = {"ext_data_control_source_v1", 1, 2, dc_source_req, 2, dc_source_ev};
static const struct wl_interface dc_offer_iface = {"ext_data_control_offer_v1", 1, 2, dc_offer_req, 1, dc_offer_ev};

struct clipboard_wl_owner {
  const struct clipboard_payload *payload;
  struct wl_seat *seat;
  struct wl_proxy *ext, *wlr;
  int finished;
};

static void clipboard_wl_global(void *data, struct wl_registry *registry, uint32_t name, const char *iface,
                                uint32_t version) {
  struct clipboard_wl_owner *owner = data;
  (void)version;
  if (!owner->seat && !strcmp(iface, wl_seat_interface.name))
    owner->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
  else if (!owner->ext && !strcmp(iface, ext_dc_iface.name))
    owner->ext = wl_registry_bind(registry, name, &ext_dc_iface, 1);
  else if (!owner->wlr && !strcmp(iface, wlr_dc_iface.name))
    owner->wlr = wl_registry_bind(registry, name, &wlr_dc_iface, 1);
}

static void clipboard_wl_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
  (void)data, (void)registry, (void)name;
}

static int64_t clipboard_wl_ms(void) {
  struct timespec now = {0};
  return clock_gettime(CLOCK_MONOTONIC, &now) ? -1 : (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void clipboard_wl_write(int fd, const struct clipboard_payload *payload) {
  enum { IDLE_TIMEOUT_MS = 5000, CHUNK = 65536 };
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
    return;
  int64_t until = clipboard_wl_ms() + IDLE_TIMEOUT_MS;
  for (size_t sent = 0; sent < payload->size;) {
    size_t bytes = payload->size - sent;
    ssize_t n = write(fd, payload->data + sent, bytes < CHUNK ? bytes : CHUNK);
    if (n > 0) {
      sent += (size_t)n;
      until = clipboard_wl_ms() + IDLE_TIMEOUT_MS;
      continue;
    }
    if (n == 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK))
      break;
    int64_t now = clipboard_wl_ms();
    if (now < 0 || now >= until)
      break;
    struct pollfd p = {fd, POLLOUT, 0};
    int ready = poll(&p, 1, (int)(until - now));
    if (ready < 0 && errno == EINTR)
      continue;
    if (ready <= 0 || p.revents != POLLOUT)
      break;
  }
}

static int clipboard_wl_source(const void *data, void *proxy, uint32_t opcode, const struct wl_message *message,
                               union wl_argument *args) {
  struct clipboard_wl_owner *owner = (void *)data;
  (void)proxy, (void)message;
  if (opcode == 0) {
    int fd = args[1].h;
    for (const char *const *type = owner->payload->types; *type; type++)
      if (!strcmp(*type, args[0].s)) {
        clipboard_wl_write(fd, owner->payload);
        break;
      }
    close(fd);
  } else if (opcode == 1)
    owner->finished = 1;
  return 0;
}

static int clipboard_wl_device(const void *data, void *proxy, uint32_t opcode, const struct wl_message *message,
                               union wl_argument *args) {
  (void)proxy, (void)message;
  if ((opcode == 1 || opcode == 3) && args[0].o) {
    struct wl_proxy *offer = (struct wl_proxy *)args[0].o;
    wl_proxy_marshal(offer, 1);
    wl_proxy_destroy(offer);
  } else if (opcode == 2)
    ((struct clipboard_wl_owner *)data)->finished = 1;
  return 0;
}

static void clipboard_wl_serve(int ready, const struct clipboard_payload *payload) {
  struct wl_display *display = wl_display_connect(NULL);
  if (!display)
    return;
  static const struct wl_registry_listener listener = {clipboard_wl_global, clipboard_wl_global_remove};
  struct clipboard_wl_owner owner = {.payload = payload};
  wl_registry_add_listener(wl_display_get_registry(display), &listener, &owner);
  if (wl_display_roundtrip(display) < 0 || (!owner.ext && !owner.wlr) || !owner.seat)
    return;
  struct wl_proxy *manager = owner.ext ? owner.ext : owner.wlr;
  struct wl_proxy *source = wl_proxy_marshal_constructor(manager, 0, &dc_source_iface, NULL);
  struct wl_proxy *device = wl_proxy_marshal_constructor(manager, 1, &dc_device_iface, NULL, owner.seat);
  if (!source || !device || wl_proxy_add_dispatcher(source, clipboard_wl_source, &owner, NULL) < 0 ||
      wl_proxy_add_dispatcher(device, clipboard_wl_device, &owner, NULL) < 0)
    return;
  for (const char *const *type = payload->types; *type; type++)
    wl_proxy_marshal(source, 0, *type);
  wl_proxy_marshal(device, 0, source);
  if (wl_display_roundtrip(display) < 0 || owner.finished)
    return;
  clipboard_started(ready);
  while (!owner.finished && wl_display_dispatch(display) >= 0) {
  }
  wl_display_disconnect(display);
}

static inline int clipboard_wayland(const unsigned char *bytes, size_t size, const char *const *types) {
  struct clipboard_payload payload = {bytes, size, types};
  return clipboard_start(clipboard_wl_serve, &payload);
}
#endif
