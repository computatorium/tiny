#include "brush_picker.h"

#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
#include "brush_preview.h"
#include "menu.h"
#include "theme.h"
#include "../edit.h"
#include <dlfcn.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(__ELF__)
#pragma weak dlopen
#pragma weak dlsym
#pragma weak dlclose
#endif

typedef void (*MenuPosition)(void *, int *, int *, int *, void *);
typedef void (*Signal)(void);
typedef void (*DestroyNotify)(void *);
struct gdk_rgba {
  double red, green, blue, alpha;
};
struct gdk_rectangle {
  int x, y, width, height;
};

static struct {
  int (*gtk_init_check)(int *, char ***);
  void (*gdk_set_allowed_backends)(const char *);
  void *(*gdk_display_get_default)(void);
  uintptr_t (*gdk_x11_display_get_type)(void);
  int (*g_type_check_instance_is_a)(void *, uintptr_t);
  void *(*gdk_x11_window_foreign_new_for_display)(void *, unsigned long);
  int (*gdk_window_get_origin)(void *, int *, int *);
  int (*gdk_window_get_scale_factor)(void *);
  int (*gdk_event_get_keyval)(const void *, unsigned *);
  void *(*gdk_window_get_screen)(void *);
  int (*gdk_screen_get_monitor_at_point)(void *, int, int);
  void (*gdk_screen_get_monitor_workarea)(void *, int, struct gdk_rectangle *);
  void *(*gdk_display_get_default_seat)(void *);
  void *(*gdk_seat_get_pointer)(void *);
  void *(*gtk_menu_new)(void);
  void (*gtk_menu_set_screen)(void *, void *);
  void (*gtk_menu_set_monitor)(void *, int);
  void (*gtk_menu_popup_for_device)(void *, void *, void *, void *, MenuPosition, void *, DestroyNotify, unsigned,
                                    uint32_t);
  void (*gtk_menu_shell_append)(void *, void *);
  void (*gtk_menu_shell_select_item)(void *, void *);
  void (*gtk_menu_popdown)(void *);
  void *(*gtk_check_menu_item_new)(void);
  void (*gtk_check_menu_item_set_active)(void *, int);
  void (*gtk_check_menu_item_set_draw_as_radio)(void *, int);
  void *(*gtk_box_new)(int, int);
  void (*gtk_box_pack_start)(void *, void *, int, int, unsigned);
  void (*gtk_container_add)(void *, void *);
  void *(*gtk_label_new)(const char *);
  void (*gtk_label_set_xalign)(void *, float);
  void *(*gtk_widget_get_accessible)(void *);
  void (*atk_object_set_name)(void *, const char *);
  void (*gtk_widget_show_all)(void *);
  void *(*gtk_widget_get_screen)(void *);
  void (*gtk_widget_get_preferred_width)(void *, int *, int *);
  void (*gtk_widget_get_preferred_height)(void *, int *, int *);
  int (*gtk_widget_get_mapped)(void *);
  void (*gtk_widget_destroy)(void *);
  void *(*g_object_ref_sink)(void *);
  void (*g_object_unref)(void *);
  unsigned long (*g_signal_connect_data)(void *, const char *, Signal, void *, Signal, int);
  int (*g_main_context_iteration)(void *, int);
  void *(*gdk_pixbuf_new)(int, int, int, int, int);
  uint8_t *(*gdk_pixbuf_get_pixels)(const void *);
  int (*gdk_pixbuf_get_rowstride)(const void *);
  void *(*gdk_cairo_surface_create_from_pixbuf)(const void *, int, void *);
  int (*cairo_surface_status)(void *);
  void (*cairo_surface_destroy)(void *);
  void *(*gtk_image_new_from_surface)(void *);
  void *(*gtk_color_chooser_dialog_new)(const char *, void *);
  void (*gtk_dialog_response)(void *, int);
  void (*gtk_color_chooser_set_use_alpha)(void *, int);
  void (*gtk_color_chooser_set_rgba)(void *, const struct gdk_rgba *);
  void (*gtk_color_chooser_get_rgba)(void *, struct gdk_rgba *);
  void (*gtk_window_set_modal)(void *, int);
  void (*gtk_window_present)(void *);
  void (*gtk_widget_realize)(void *);
  void *(*gtk_widget_get_window)(void *);
  void (*gdk_window_set_transient_for)(void *, void *);
  int (*gdk_wayland_window_set_transient_for_exported)(void *, const char *);
} gtk;

#ifdef HAVE_X11
static struct {
  void *menu;
  int x, y, selected, closed;
} picker;
#endif

static struct {
  void *dialog;
  int finished, accepted;
} color;

static void *gtk_library;
#define LOAD(name) (memcpy(&gtk.name, &(void *){dlsym(gtk_library, #name)}, sizeof gtk.name), gtk.name != NULL)

static int gtk_available(int x11) {
  static int attempted, ready, selected;
  if (attempted)
    return ready && selected == x11;
  attempted = 1;
  selected = x11;
#if defined(__ELF__)
  if (!dlopen || !dlsym || !dlclose)
    return 0;
#endif
  gtk_library = dlopen("libgtk-3.so.0", RTLD_LAZY | RTLD_LOCAL);
  if (!gtk_library)
    return 0;
  _Static_assert(sizeof(void *) == sizeof(void (*)(void)), "dlsym pointer representation");
  if (!(LOAD(gtk_init_check) && LOAD(gdk_set_allowed_backends) && LOAD(gdk_display_get_default) &&
        LOAD(gtk_widget_destroy) && LOAD(g_object_ref_sink) && LOAD(g_object_unref) && LOAD(g_signal_connect_data) &&
        LOAD(g_main_context_iteration) && LOAD(gtk_widget_get_accessible) && LOAD(atk_object_set_name) &&
        LOAD(gtk_widget_show_all) && LOAD(gtk_widget_get_mapped) && LOAD(gtk_color_chooser_dialog_new) &&
        LOAD(gtk_color_chooser_set_rgba) && LOAD(gtk_color_chooser_get_rgba) && LOAD(gtk_color_chooser_set_use_alpha) &&
        LOAD(gtk_dialog_response) && LOAD(gdk_event_get_keyval) && LOAD(gtk_window_set_modal) &&
        LOAD(gtk_window_present) && LOAD(gtk_widget_realize) && LOAD(gtk_widget_get_window) &&
        LOAD(gdk_window_set_transient_for))) {
    dlclose(gtk_library);
    return 0;
  }
  if (x11 && !(LOAD(gdk_x11_display_get_type) && LOAD(g_type_check_instance_is_a) &&
               LOAD(gdk_x11_window_foreign_new_for_display))) {
    dlclose(gtk_library);
    return 0;
  }
  (void)LOAD(gdk_wayland_window_set_transient_for_exported);
  gtk.gdk_set_allowed_backends(x11 ? "x11" : "wayland");
  ready = gtk.gtk_init_check(NULL, NULL);
  return ready;
}

#ifdef HAVE_X11
static int gtk_brush_available(void) {
  static int attempted, ready;
  if (attempted)
    return ready;
  attempted = 1;
  if (!gtk_available(1))
    return 0;
  ready = LOAD(gdk_window_get_origin) && LOAD(gdk_window_get_scale_factor) && LOAD(gdk_window_get_screen) &&
          LOAD(gdk_screen_get_monitor_at_point) && LOAD(gdk_screen_get_monitor_workarea) &&
          LOAD(gtk_menu_set_monitor) && LOAD(gdk_display_get_default_seat) && LOAD(gdk_seat_get_pointer) &&
          LOAD(gtk_menu_new) && LOAD(gtk_menu_set_screen) && LOAD(gtk_menu_popup_for_device) &&
          LOAD(gtk_menu_shell_append) && LOAD(gtk_menu_shell_select_item) && LOAD(gtk_menu_popdown) &&
          LOAD(gtk_check_menu_item_new) && LOAD(gtk_check_menu_item_set_active) &&
          LOAD(gtk_check_menu_item_set_draw_as_radio) && LOAD(gtk_box_new) && LOAD(gtk_box_pack_start) &&
          LOAD(gtk_container_add) && LOAD(gtk_label_new) && LOAD(gtk_label_set_xalign) && LOAD(gtk_widget_get_screen) &&
          LOAD(gtk_widget_get_preferred_width) && LOAD(gtk_widget_get_preferred_height) && LOAD(gdk_pixbuf_new) &&
          LOAD(gdk_pixbuf_get_pixels) && LOAD(gdk_pixbuf_get_rowstride) && LOAD(gdk_cairo_surface_create_from_pixbuf) &&
          LOAD(cairo_surface_status) && LOAD(cairo_surface_destroy) && LOAD(gtk_image_new_from_surface);
  return ready;
}
#endif
#undef LOAD

static void *x11_owner(uintptr_t owner) {
  void *display = gtk.gdk_display_get_default();
  return display && gtk.g_type_check_instance_is_a(display, gtk.gdk_x11_display_get_type())
             ? gtk.gdk_x11_window_foreign_new_for_display(display, (unsigned long)owner)
             : NULL;
}

static void native_name(void *widget, const char *label) {
  void *accessible = gtk.gtk_widget_get_accessible(widget);
  if (accessible)
    gtk.atk_object_set_name(accessible, label);
}

#ifdef HAVE_X11
static void *stroke_image(void *window, int scale, int kind, int size, uint32_t rgba, uint32_t background) {
  const int w = 106 * scale, h = 24 * scale;
  uint32_t *raster = malloc((size_t)w * h * sizeof *raster);
  if (!raster)
    return NULL;
  for (int i = 0; i < w * h; i++)
    raster[i] = background;
  view_brush_preview(raster, w, 0, 0, w, h, kind, size, rgba, background, scale);
  void *pixbuf = gtk.gdk_pixbuf_new(0, 0, 8, w, h); // GDK_COLORSPACE_RGB
  void *image = NULL;
  if (pixbuf) {
    uint8_t *data = gtk.gdk_pixbuf_get_pixels(pixbuf);
    int stride = gtk.gdk_pixbuf_get_rowstride(pixbuf);
    for (int y = 0; y < h; y++) {
      uint8_t *row = data + (size_t)y * stride;
      for (int x = 0; x < w; x++) {
        uint32_t pixel = raster[(size_t)y * w + x];
        row[3 * x] = (uint8_t)(pixel >> 16);
        row[3 * x + 1] = (uint8_t)(pixel >> 8);
        row[3 * x + 2] = (uint8_t)pixel;
      }
    }
    void *surface = gtk.gdk_cairo_surface_create_from_pixbuf(pixbuf, scale, window);
    if (surface) {
      if (!gtk.cairo_surface_status(surface))
        image = gtk.gtk_image_new_from_surface(surface);
      gtk.cairo_surface_destroy(surface);
    }
    gtk.g_object_unref(pixbuf);
  }
  free(raster);
  return image;
}

static void position_menu(void *menu, int *x, int *y, int *push_in, void *data) {
  (void)data;
  *x = picker.x;
  *y = picker.y;
  *push_in = 0;
  void *screen = gtk.gtk_widget_get_screen(menu);
  int monitor = gtk.gdk_screen_get_monitor_at_point(screen, *x, *y);
  if (monitor < 0)
    return;
  struct gdk_rectangle work;
  int w, h;
  gtk.gdk_screen_get_monitor_workarea(screen, monitor, &work);
  gtk.gtk_widget_get_preferred_width(menu, NULL, &w);
  gtk.gtk_widget_get_preferred_height(menu, NULL, &h);
  if (*y + h > work.y + work.height)
    *y -= h;
  *x = (int)fmax(work.x, fmin(*x, work.x + work.width - w));
  *y = (int)fmax(work.y, fmin(*y, work.y + work.height - h));
  gtk.gtk_menu_set_monitor(menu, monitor);
}

static void chosen(void *item, void *key) {
  (void)item;
  picker.selected = (int)(intptr_t)key;
}

static void dismissed(void *menu, void *data) {
  (void)data;
  if (picker.menu == menu)
    picker.closed = 1;
}

void view_brush_picker_native_close(void) {
  void *menu = picker.menu;
  if (!menu)
    return;
  picker.menu = NULL;
  picker.selected = picker.closed = 0;
  gtk.gtk_menu_popdown(menu);
  gtk.gtk_widget_destroy(menu);
  gtk.g_object_unref(menu);
}

static int add_brushes(void *menu, void *window, int scale, void **selected) {
  const struct view_menu_group *group = view_menu_group(VIEW_MENU_BRUSH_TYPE);
  int size = view_brush_size(), current = view_brush_type();
  uint32_t rgba = view_brush_color(), background = view_theme()->panel;
  int count = 0;
  for (size_t i = 0; i < group->count; i++) {
    const struct view_menu_item *spec = &group->items[i];
    int kind = spec->key - K_BRUSH_TYPE_BASE;
    if ((unsigned)kind >= IM_BRUSH_COUNT)
      continue;

    void *preview = stroke_image(window, scale, kind, size, rgba, background);
    if (!preview)
      return 0;
    void *item = gtk.gtk_check_menu_item_new();
    void *box = gtk.gtk_box_new(0, 9); // GTK_ORIENTATION_HORIZONTAL
    void *label = gtk.gtk_label_new(spec->label);
    gtk.gtk_label_set_xalign(label, 0);
    gtk.gtk_box_pack_start(box, label, 1, 1, 0);
    gtk.gtk_box_pack_start(box, preview, 0, 0, 0);
    gtk.gtk_container_add(item, box);
    gtk.gtk_check_menu_item_set_draw_as_radio(item, 1);
    gtk.gtk_check_menu_item_set_active(item, kind == current);
    if (kind == current)
      *selected = item;
    native_name(item, spec->label);
    gtk.g_signal_connect_data(item, "activate", (Signal)chosen, (void *)(intptr_t)spec->key, NULL, 0);
    gtk.gtk_menu_shell_append(menu, item);
    count++;
  }
  return count != 0;
}

int view_brush_picker_native_open(uintptr_t owner, double x, double y) {
  view_brush_picker_native_close();
  if (!owner || !isfinite(x) || !isfinite(y) || !gtk_brush_available())
    return 0;
  void *display = gtk.gdk_display_get_default();
  if (!display || !gtk.g_type_check_instance_is_a(display, gtk.gdk_x11_display_get_type()))
    return 0;
  void *seat = gtk.gdk_display_get_default_seat(display);
  void *device = seat ? gtk.gdk_seat_get_pointer(seat) : NULL;
  if (!device)
    return 0;
  void *window = x11_owner(owner);
  if (!window)
    return 0;
  int scale = gtk.gdk_window_get_scale_factor(window), origin_x = 0, origin_y = 0;
  gtk.gdk_window_get_origin(window, &origin_x, &origin_y);
  if (scale < 1)
    scale = 1;
  double anchor_x = origin_x + floor(x / scale), anchor_y = origin_y + ceil(y / scale);
  if (anchor_x < INT_MIN || anchor_x > INT_MAX || anchor_y < INT_MIN || anchor_y > INT_MAX) {
    gtk.g_object_unref(window);
    return 0;
  }
  picker.x = (int)anchor_x;
  picker.y = (int)anchor_y;
  picker.menu = gtk.g_object_ref_sink(gtk.gtk_menu_new());
  gtk.gtk_menu_set_screen(picker.menu, gtk.gdk_window_get_screen(window));
  native_name(picker.menu, "Brushes");
  void *selected = NULL;
  int built = add_brushes(picker.menu, window, scale > 4 ? 4 : scale, &selected);
  gtk.g_object_unref(window);
  if (!built) {
    view_brush_picker_native_close();
    return 0;
  }
  gtk.g_signal_connect_data(picker.menu, "deactivate", (Signal)dismissed, NULL, NULL, 0);
  gtk.g_signal_connect_data(picker.menu, "selection-done", (Signal)dismissed, NULL, NULL, 0);
  gtk.gtk_widget_show_all(picker.menu);
  gtk.gtk_menu_popup_for_device(picker.menu, device, NULL, NULL, position_menu, NULL, NULL, 0, 0);
  if (!gtk.gtk_widget_get_mapped(picker.menu)) {
    view_brush_picker_native_close();
    return 0;
  }
  if (selected)
    gtk.gtk_menu_shell_select_item(picker.menu, selected);
  return 1;
}

int view_brush_picker_native_active(void) { return picker.menu != NULL; }

int view_brush_picker_native_poll(void) {
  if (!picker.menu)
    return 0;
  for (int i = 0; i < 16 && !picker.closed && !picker.selected && gtk.g_main_context_iteration(NULL, 0); i++) {
  }
  if (!picker.closed && !picker.selected)
    return 0;
  int result = picker.selected;
  view_brush_picker_native_close();
  return result;
}
#endif

static void color_response(void *dialog, int response, void *data) {
  (void)data;
  if (color.dialog == dialog) {
    color.finished = 1;
    color.accepted = response == -5; // GTK_RESPONSE_OK
  }
}

static void color_destroy(void *widget, void *data) {
  (void)data;
  if (color.dialog == widget)
    color.finished = 1;
}

static int color_key(void *dialog, const void *event, void *data) {
  (void)data;
  unsigned key;
  if (!gtk.gdk_event_get_keyval(event, &key) || key != 0xff1b) // GDK_KEY_Escape
    return 0;
  gtk.gtk_dialog_response(dialog, -6); // GTK_RESPONSE_CANCEL
  return 1;
}

static void color_remove(void) {
  void *dialog = color.dialog;
  color.dialog = NULL;
  gtk.gtk_widget_destroy(dialog);
  gtk.g_object_unref(dialog);
}

int view_color_native_open(uintptr_t owner, const char *wayland_parent) {
  if (color.dialog)
    return 1;
  if (!gtk_available(owner != 0))
    return 0;
  void *parent = owner ? x11_owner(owner) : NULL;
  if (owner && !parent)
    return 0;
  const char *title = view_color_title();
  void *dialog = gtk.g_object_ref_sink(gtk.gtk_color_chooser_dialog_new(title, NULL));
  native_name(dialog, title);
  uint32_t rgba = view_color_initial();
  struct gdk_rgba initial = {(rgba >> 24) / 255., ((rgba >> 16) & 255) / 255., ((rgba >> 8) & 255) / 255.,
                             (rgba & 255) / 255.};
  gtk.gtk_color_chooser_set_use_alpha(dialog, 1);
  gtk.gtk_color_chooser_set_rgba(dialog, &initial);
  gtk.gtk_window_set_modal(dialog, 1);
  gtk.gtk_widget_realize(dialog);
  void *window = gtk.gtk_widget_get_window(dialog);
  if (parent) {
    gtk.gdk_window_set_transient_for(window, parent);
    gtk.g_object_unref(parent);
  } else if (wayland_parent && *wayland_parent && gtk.gdk_wayland_window_set_transient_for_exported)
    gtk.gdk_wayland_window_set_transient_for_exported(window, wayland_parent);
  color.dialog = dialog;
  color.finished = color.accepted = 0;
  gtk.g_signal_connect_data(dialog, "response", (Signal)color_response, NULL, NULL, 0);
  gtk.g_signal_connect_data(dialog, "destroy", (Signal)color_destroy, NULL, NULL, 0);
  gtk.g_signal_connect_data(dialog, "key-press-event", (Signal)color_key, NULL, NULL, 0);
  gtk.gtk_widget_show_all(dialog);
  gtk.gtk_window_present(dialog);
  if (!gtk.gtk_widget_get_mapped(dialog)) {
    color_remove();
    return 0;
  }
  return 1;
}

int view_color_native_active(void) { return color.dialog != NULL; }

static uint32_t color_byte(double value) { return (uint32_t)lround(fmax(0, fmin(1, value)) * 255); }

int view_color_native_poll(void) {
  if (!color.dialog)
    return 0;
  for (int i = 0; i < 16 && !color.finished && gtk.g_main_context_iteration(NULL, 0); i++) {
  }
  if (!color.finished)
    return 0;
  if (color.accepted) {
    struct gdk_rgba rgba;
    gtk.gtk_color_chooser_get_rgba(color.dialog, &rgba);
    view_color_accept(color_byte(rgba.red) << 24 | color_byte(rgba.green) << 16 | color_byte(rgba.blue) << 8 |
                      color_byte(rgba.alpha));
  } else
    view_color_cancel();
  color_remove();
  return 1;
}

void view_color_native_close(void) {
  if (color.dialog) {
    color_remove();
    view_color_cancel();
  }
}
#endif
