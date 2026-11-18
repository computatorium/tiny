static const struct wl_message positioner_requests[] = {
    {"destroy", "", NULL},     {"set_size", "ii", NULL},   {"set_anchor_rect", "iiii", NULL},
    {"set_anchor", "u", NULL}, {"set_gravity", "u", NULL}, {"set_constraint_adjustment", "u", NULL},
    {"set_offset", "ii", NULL}};
static const struct wl_interface positioner_if = {"xdg_positioner", 1, 7, positioner_requests, 0, NULL};
static const struct wl_interface *grab_args[] = {&wl_seat_interface, NULL};
static const struct wl_message popup_req[] = {{"destroy", "", NULL}, {"grab", "ou", grab_args}};
static const struct wl_message popup_ev[] = {{"configure", "iiii", NULL}, {"popup_done", "", NULL}};
static const struct wl_interface popup_if = {"xdg_popup", 1, 2, popup_req, 2, popup_ev};

static void dismiss_popup(void) {
  if (!popup.surface)
    return;
  clear_tablet_surface(popup.surface);
  if (pointer_surface == popup.surface)
    pointer_surface = NULL;
  if (keyboard_surface == popup.surface)
    keyboard_surface = NULL;
  if (popup.frame)
    wl_callback_destroy(popup.frame);
  for (int i = 0; i < 2; i++)
    release_slot(&popup.slots[i]);
  if (popup.role) {
    wl_proxy_marshal(popup.role, 0);
    wl_proxy_destroy(popup.role);
  }
  if (popup.xdg) {
    wl_proxy_marshal(popup.xdg, 0);
    wl_proxy_destroy(popup.xdg);
  }
  wl_surface_destroy(popup.surface);
  memset(&popup, 0, sizeof popup);
  menu_surface = NULL;
  menu.open = 0;
  pending = paint.pending = 1;
}
static void popup_geometry(void *data, struct wl_proxy *role, int32_t x, int32_t y, int32_t w, int32_t h) {
  (void)data, (void)role, (void)x, (void)y;
  if (w > 0 && h > 0)
    view_popup_resize(&menu, w, h, 0, 0);
}
static void popup_done(void *data, struct wl_proxy *role) {
  (void)data, (void)role;
  dismiss_popup();
}
static void popup_ack(void *data, struct wl_proxy *xdg, uint32_t serial) {
  (void)data;
  wl_proxy_marshal(xdg, 4, serial);
  popup.ready = popup.dirty = 1;
}
static void (*popup_events[])(void) = {(void (*)(void))popup_geometry, (void (*)(void))popup_done};
static void (*popup_surface_events[])(void) = {(void (*)(void))popup_ack};
static void popup_redraw(void) {
  if (!popup.surface)
    return;
  if (!menu.open) {
    dismiss_popup();
    return;
  }
  if (!popup.ready || !popup.dirty || popup.frame)
    return;
  struct slot *slot = ready_slot(popup.slots);
  if (!slot)
    return;
  if (menu.w > INT_MAX / popup.scale || menu.h > INT_MAX / popup.scale ||
      !resize_slot(slot, menu.w * popup.scale, menu.h * popup.scale)) {
    dismiss_popup();
    return;
  }
  view_popup_draw(&menu, slot->pix, slot->w, slot->h, popup.scale);
  ViewRect area = {0, 0, slot->w, slot->h};
  if (!present(popup.surface, &popup.frame, slot, popup.scale, &area, 1))
    dismiss_popup();
  else
    popup.dirty = 0;
}
static void open_page(struct wl_surface *owner, uint32_t serial, ViewRect anchor, enum view_menu_page page) {
  dismiss_popup();
  int floating = owner && owner == paint.surface;
  owner = floating ? paint.surface : surf;
  int width = floating ? paint.width : logical_w, height = floating ? paint.height : logical_h;
  int x = anchor.x, y = anchor.y;
  view_popup_open_page(&menu, 640, 600, 0, 0, page);
  if (owner) {
    popup.surface = wl_compositor_create_surface(comp);
    struct wl_proxy *positioner =
        popup.surface ? wl_proxy_marshal_constructor_versioned(wm, 1, &positioner_if, 1, NULL) : NULL;
    if (positioner) {
      popup.xdg = wl_proxy_marshal_constructor_versioned(wm, 2, &xdg_surface_if, 1, NULL, popup.surface);
      wl_proxy_marshal(positioner, 1, menu.w, menu.h);
      wl_proxy_marshal(positioner, 2, x, y, anchor.w, anchor.h);
      // Open above the Paint controls even when the compositor leaves positioning unconstrained.
      wl_proxy_marshal(positioner, 3, 5u);
      wl_proxy_marshal(positioner, 4, 7u);
      wl_proxy_marshal(positioner, 5, 63u);
      if (popup.xdg) {
        wl_proxy_add_listener(popup.xdg, popup_surface_events, NULL);
        popup.role = wl_proxy_marshal_constructor_versioned(popup.xdg, 2, &popup_if, 1, NULL,
                                                            floating ? paint.xdg_surface : xsurf, positioner);
      }
      wl_proxy_marshal(positioner, 0);
      wl_proxy_destroy(positioner);
    }
    if (popup.role) {
      wl_proxy_add_listener(popup.role, popup_events, NULL);
      if (seat && serial) {
        wl_proxy_marshal(popup.role, 1, seat, serial);
        popup.grabbed = 1;
      }
      menu_surface = popup.surface;
      popup.owner = owner;
      popup.scale = floating ? paint.scale : scale;
      wl_surface_commit(popup.surface);
      return;
    }
    dismiss_popup();
  }
  menu_surface = owner;
  menu_x = x;
  menu_y = y + anchor.h;
  view_popup_open_page(&menu, width, height, menu_x, menu_y, page);
  pending = paint.pending = 1;
}
